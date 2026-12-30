#include "apps.h"
#include "child_process.h"
#include "console.h"
#include "event.h"
#include "mutex.h"
#include "threads.h"
#include "handle_channel.h"
#include "file_names.h"
#include "hid_device.h"
#include "pipe.h"
#include "section.h"
#include "security_attributes.h"
#include "kernel_context.h"
#include "file_attributes.h"
#include "file_objects.h"
#include "file_security.h"
#include "file_sharing.h"
#include "restart.h"
#include "confine.h"
#include "sandbox.h"
#include "status_errors.h"
#include "text.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <fcntl.h>
#include <map>
#include <optional>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <poll.h>
#include <sys/time.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace raven {

FileWindow::~FileWindow()
{
	if (base)
		::munmap(base, length);
}

const uint8_t *FileWindow::at(int descriptor, uint64_t position, size_t size)
{
	if (!base || position < start || position + size > start + length) {
		if (base)
			::munmap(std::exchange(base, nullptr), length);
		start = position & ~(step - 1);
		if (size > length - step)
			return nullptr;
		void *const mapped = ::mmap(nullptr, length, PROT_READ, MAP_SHARED, descriptor, off_t(start));
		if (mapped == MAP_FAILED)
			return nullptr;
		base = static_cast<uint8_t *>(mapped);
	}
	return base + (position - start);
}

FileObject::~FileObject()
{
	if (guest_descriptor >= 0)
		drop_guest_descriptor(guest_descriptor);
	if (descriptor >= 0)
		::close(descriptor);
	if (lock_descriptor >= 0)
		::close(lock_descriptor);
	if (share_descriptor >= 0)
		::close(share_descriptor);
	if (flags & 0x04000000U) {
		if (!host_remove(path, directory && !link))
			app_layer().hide(path);
	}
}

namespace {

// Opens a host file. A confined runtime cannot open a host path granted after it started (by the file dialog, while the program runs):
// the broker opens that one.
int open_host(const std::filesystem::path &host, int flags, mode_t mode = 0)
{
	int descriptor = ::open(host.c_str(), flags | O_CLOEXEC, mode);
	if (descriptor < 0 && errno == EACCES && confined()) {
		descriptor = brokered_open(host, flags, mode);
		if (descriptor < 0)
			errno = EACCES;
	}
	return descriptor;
}

// A folder held open from a check to a change in it, made by its descriptor: a junction swapped into its path meanwhile cannot move the
// change to another folder.
struct HeldFolder {
	int descriptor;
	explicit HeldFolder(const std::filesystem::path &folder) : descriptor(::open(folder.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC)) {}
	HeldFolder(const HeldFolder &) = delete;
	HeldFolder &operator=(const HeldFolder &) = delete;
	~HeldFolder()
	{
		if (descriptor >= 0)
			::close(descriptor);
	}
	// The folder's name through its descriptor, which the host follows to wherever the folder is now.
	std::filesystem::path proc() const { return "/proc/self/fd/" + std::to_string(descriptor); }
};

// A moved relative symbolic link keeps its text, so moving it or its parent folder to a shallower directory can make it leave the drives.
bool rename_keeps_links_in_drives(const NativePaths &paths, const std::filesystem::path &from, const std::filesystem::path &to)
{
	std::error_code error;
	const auto status = std::filesystem::symlink_status(from, error);
	if (error)
		return true;
	if (!std::filesystem::is_symlink(status) && !std::filesystem::is_directory(status))
		return true;
	const auto dest_parent = paths.real_folder(to.parent_path());
	const auto link_ok = [&](const std::filesystem::path &link, const std::filesystem::path &new_parent) {
		std::error_code read_error;
		const auto target = std::filesystem::read_symlink(link, read_error);
		if (read_error)
			return false;
		if (target.is_absolute())
			return true;
		return dest_parent && paths.in_drives((new_parent / target).lexically_normal());
	};
	if (std::filesystem::is_symlink(status))
		return link_ok(from, dest_parent ? *dest_parent : std::filesystem::path());
	for (const auto &entry : std::filesystem::recursive_directory_iterator(from, std::filesystem::directory_options::skip_permission_denied, error)) {
		std::error_code entry_error;
		if (!entry.is_symlink(entry_error))
			continue;
		const auto relative = entry.path().lexically_relative(from);
		const auto new_parent = dest_parent ? (*dest_parent / to.filename() / relative).parent_path() : std::filesystem::path();
		if (!link_ok(entry.path(), new_parent))
			return false;
	}
	return !error;
}

constexpr uint64_t invalid_handle = UINT64_MAX;

uint64_t filetime(const timespec &time)
{
	return (uint64_t(time.tv_sec) * 10000000ULL) + uint64_t(time.tv_nsec) / 100 + filetime_epoch_offset;
}

timespec timespec_from(uint64_t ticks)
{
	const uint64_t since_unix = ticks - filetime_epoch_offset;
	return {time_t(since_unix / 10000000ULL), long(since_unix % 10000000ULL * 100)};
}

uint32_t attributes_of(const struct stat &metadata, std::string_view name, std::optional<uint32_t> kept)
{
	uint32_t attributes = S_ISDIR(metadata.st_mode) ? attribute_directory : attribute_archive;
	if (S_ISLNK(metadata.st_mode))
		attributes |= attribute_reparse;
	if (!(metadata.st_mode & 0222))
		attributes |= attribute_readonly;
	if (kept)
		return attributes | (*kept & (attribute_hidden | attribute_system | (S_ISDIR(metadata.st_mode) ? attribute_readonly : 0)));
	if (name.size() > 1 && name[0] == '.' && name != "..")
		attributes |= attribute_hidden;
	return attributes;
}

uint32_t attributes_of(const struct stat &metadata, const std::filesystem::path &path)
{
	return attributes_of(metadata, path.filename().native(), kept_file_attributes(path));
}

// What a handle tells of its file's attributes. One opened on a link itself tells the link: a reparse point, a folder when it points to
// one, even one gone.
uint32_t handle_attributes(const FileObject &file, const struct stat &metadata)
{
	if (!file.link)
		return attributes_of(metadata, file.path);
	struct stat target{};
	if (::stat(file.path.c_str(), &target))
		return (file.directory ? attribute_directory : attribute_archive) | attribute_reparse;
	return attributes_of(target, file.path) | attribute_reparse;
}

uint32_t error_of(int error, bool missing_parent = false)
{
	return error == ENOENT && missing_parent ? 3 : windows_error(error);
}

// Windows wildcard matching: * and ? against a file name, case-insensitively; "*.*" matches every name.
bool wildcard(std::u16string_view pattern, std::u16string_view name)
{
	if (pattern == u"*.*" || pattern == u"*")
		return true;
	size_t p = 0, n = 0, star = std::u16string_view::npos, mark = 0;
	while (n < name.size()) {
		if (p < pattern.size() && (pattern[p] == u'?' || pattern[p] == u'>' || equal_fold(pattern.substr(p, 1), name.substr(n, 1)))) {
			++p;
			++n;
		} else if (p < pattern.size() && (pattern[p] == u'*' || pattern[p] == u'<')) {
			star = p++;
			mark = n;
		} else if (star != std::u16string_view::npos) {
			p = star + 1;
			n = ++mark;
		} else {
			return false;
		}
	}
	while (p < pattern.size() && (pattern[p] == u'*' || pattern[p] == u'<' || pattern[p] == u'.'))
		++p;
	return p == pattern.size();
}

// The NTSTATUS a native file call returns for the Win32 error of the call it is built on.
uint32_t status_from_error(uint32_t error)
{
	switch (error) {
	case 2: return 0xc0000034U;
	case 3: return 0xc000003aU;
	case 5: return 0xc0000022U;
	case 6: return 0xc0000008U;
	case 24: case 87: return 0xc000000dU;
	case 32: return 0xc0000043U;
	case 80: case 183: return 0xc0000035U;
	case 109: case 232: return 0xc000014bU;
	case 112: return 0xc000007fU;
	case 123: return 0xc0000033U;
	case 145: return 0xc0000101U;
	case 267: return 0xc0000103U;
	default: return 0xc0000001U;
	}
}

// An entry of a folder. One that lies in `folder`, the descriptor of the folder `inside`, is looked at from there, so the kernel does not
// walk the whole path again for each.
FindObject::Entry entry_of(const std::filesystem::path &path, std::u16string name, int folder = -1, const std::filesystem::path &inside = {})
{
	const std::string_view whole = path.native(), above = inside.native();
	const bool near = folder >= 0 && whole.size() > above.size() + 1 && whole.starts_with(above) && whole[above.size()] == '/' &&
		whole.find('/', above.size() + 1) == whole.npos;
	const char *const place = near ? path.c_str() + above.size() + 1 : path.c_str();
	const int from = near ? folder : AT_FDCWD;
	FindObject::Entry entry{std::move(name), attribute_normal, 0, 0, 0, 0};
	struct stat metadata{};
	if (::fstatat(from, place, &metadata, AT_SYMLINK_NOFOLLOW)) {
		metadata = {};
		return entry;
	}
	struct stat target{};
	const bool link = S_ISLNK(metadata.st_mode);
	if (link && !::fstatat(from, place, &target, 0))
		metadata = target;
	// A link reports what it points at, marked as the reparse point it is.
	entry.attributes = attributes_of(metadata, whole.substr(whole.rfind('/') + 1), kept_file_attributes(from, place)) | (link ? attribute_reparse : 0);
	entry.creation = filetime(metadata.st_ctim);
	entry.access = filetime(metadata.st_atim);
	entry.write = filetime(metadata.st_mtim);
	entry.size = S_ISDIR(metadata.st_mode) ? 0 : uint64_t(metadata.st_size);
	return entry;
}

// The entries of a listing in their order. A long one is looked at by a few threads: each file takes the kernel longer than all the rest.
std::vector<FindObject::Entry> entries_of(std::vector<NativePaths::Entry> &names, const std::vector<std::pair<std::u16string, size_t>> &order,
	int folder, const std::filesystem::path &inside)
{
	constexpr size_t few = 256, most_threads = 4;
	std::vector<FindObject::Entry> entries(order.size());
	std::atomic<size_t> next{0};
	const auto work = [&] {
		constexpr size_t piece = 32;
		for (size_t from; (from = next.fetch_add(piece, std::memory_order_relaxed)) < order.size();)
			for (size_t at = from; at < std::min(from + piece, order.size()); ++at) {
				auto &[name, host] = names[order[at].second];
				entries[at] = entry_of(host, std::move(name), folder, inside);
			}
	};
	const size_t threads = order.size() < few ? 1 : std::min<size_t>(std::thread::hardware_concurrency(), most_threads);
	std::vector<std::jthread> helpers;
	if (threads > 1) {
		// The host's signals are for the threads that wait for them.
		sigset_t all, before;
		::sigfillset(&all);
		::pthread_sigmask(SIG_SETMASK, &all, &before);
		try {
			while (helpers.size() + 1 < threads)
				helpers.emplace_back(work);
		} catch (const std::system_error &) {
			// Fewer threads do the same work.
		}
		::pthread_sigmask(SIG_SETMASK, &before, nullptr);
	}
	work();
	helpers.clear();
	return entries;
}

void put32(std::span<uint8_t> bytes, size_t at, uint32_t value)
{
	std::memcpy(bytes.data() + at, &value, 4);
}

void put64(std::span<uint8_t> bytes, size_t at, uint64_t value)
{
	std::memcpy(bytes.data() + at, &value, 8);
}

// WIN32_FIND_DATAW is 592 bytes: attributes, three times, size, two reserved words, a 260-character name and a short name.
void put_find_data(std::span<uint8_t, GuestListing::entry_size> bytes, const FindObject::Entry &entry)
{
	std::memset(bytes.data(), 0, bytes.size());
	put32(bytes, 0, entry.attributes);
	put64(bytes, 4, entry.creation);
	put64(bytes, 12, entry.access);
	put64(bytes, 20, entry.write);
	put32(bytes, 28, uint32_t(entry.size >> 32));
	put32(bytes, 32, uint32_t(entry.size));
	// A reparse point names its kind in the first reserved word; every link here is a symbolic link.
	if (entry.attributes & attribute_reparse)
		put32(bytes, 36, 0xa000000cU);
	const auto name = entry.name.substr(0, 259);
	std::memcpy(bytes.data() + 44, name.data(), name.size() * 2);
}

std::vector<uint8_t> attribute_data(const FindObject::Entry &entry)
{
	std::vector<uint8_t> bytes(36);
	put32(bytes, 0, entry.attributes);
	put64(bytes, 4, entry.creation);
	put64(bytes, 12, entry.access);
	put64(bytes, 20, entry.write);
	put32(bytes, 28, uint32_t(entry.size >> 32));
	put32(bytes, 32, uint32_t(entry.size));
	return bytes;
}

}

// A change notification handle: an inotify instance watching a directory, and the directories below it when the caller asked for the
// tree. It is signaled while changes wait to be taken in by FindNextChangeNotification. Nothing announces a change to a waiter, so a
// waiter looks again at a short interval.
class ChangeNotificationObject : public KernelObject {
public:
	explicit ChangeNotificationObject(int descriptor) : descriptor(descriptor) {}
	~ChangeNotificationObject() override { ::close(descriptor); }
	int signaled(uint32_t thread) const override
	{
		(void)thread;
		pollfd entry{descriptor, POLLIN, 0};
		return ::poll(&entry, 1, 0) > 0 ? 1 : 0;
	}
	std::optional<std::chrono::steady_clock::time_point> wakes_at() const override
	{
		return std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
	}
	void take_changes()
	{
		char buffer[4096];
		while (::read(descriptor, buffer, sizeof buffer) > 0) {
		}
	}
	const int descriptor;
};

// The changes a directory handle reports through ReadDirectoryChangesW: an inotify instance on the directory, and on the directories
// below it when the caller watches the tree, with the changes seen and not yet taken. Changes wait between calls, as on Windows, so
// none is lost while the program handles the ones before.
class DirectoryWatch {
public:
	DirectoryWatch(int descriptor, std::filesystem::path root) : descriptor(descriptor), root(std::move(root)) {}
	~DirectoryWatch() { ::close(descriptor); }
	const int descriptor;
	const std::filesystem::path root;
	uint32_t filter = 0;
	bool tree = false;
	// Watches a directory given by its path below the root, and with the tree every directory below it.
	void watch(const std::filesystem::path &relative)
	{
		const int watch = ::inotify_add_watch(descriptor, (root / relative).c_str(), IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO |
			IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB | IN_ONLYDIR);
		if (watch < 0)
			return;
		folders[watch] = relative;
		if (!tree)
			return;
		std::error_code error;
		for (std::filesystem::directory_iterator walk(root / relative, std::filesystem::directory_options::skip_permission_denied, error), end;
			!error && walk != end; walk.increment(error))
			if (walk->is_directory(error) && !walk->is_symlink(error))
				this->watch(relative / walk->path().filename());
	}
	// Takes in what inotify has seen. A rename inside the watch reads as the old name and the new one; a name moved in or out of it
	// reads as added or removed.
	void gather()
	{
		alignas(inotify_event) char buffer[8192];
		ssize_t count;
		while ((count = ::read(descriptor, buffer, sizeof buffer)) > 0) {
			for (ssize_t at = 0; at < count;) {
				const auto *event = reinterpret_cast<const inotify_event *>(buffer + at);
				at += ssize_t(sizeof(inotify_event) + event->len);
				if (event->mask & IN_Q_OVERFLOW) {
					overflowed = true;
					continue;
				}
				if (event->mask & IN_IGNORED) {
					folders.erase(event->wd);
					continue;
				}
				const auto folder = folders.find(event->wd);
				if (folder == folders.end() || !event->len)
					continue;
				const auto relative = folder->second / event->name;
				const bool directory = event->mask & IN_ISDIR;
				if (moved && !((event->mask & IN_MOVED_TO) && event->cookie == moved_cookie))
					flush_move();
				if (directory && tree && (event->mask & (IN_CREATE | IN_MOVED_TO)))
					watch(relative);
				if (!(filter & (directory ? 2U : 1U)) && (event->mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)))
					continue;
				if (event->mask & IN_CREATE)
					add(1, relative);
				else if (event->mask & IN_DELETE)
					add(2, relative);
				else if (event->mask & IN_MOVED_FROM) {
					moved = relative;
					moved_cookie = event->cookie;
				} else if (event->mask & IN_MOVED_TO) {
					if (moved) {
						add(4, *moved);
						add(5, relative);
						moved.reset();
					} else {
						add(1, relative);
					}
				} else if (((event->mask & (IN_MODIFY | IN_CLOSE_WRITE)) && (filter & 0x18)) || ((event->mask & IN_ATTRIB) && (filter & 0x17c)))
					add(3, relative);
			}
		}
		flush_move();
	}
	bool ready() const { return overflowed || !changes.empty(); }
	// FILE_NOTIFY_INFORMATION records for as many changes as the buffer holds: the offset of the next record, the action, the length
	// of the name in bytes and the name, each record starting on a 4-byte boundary. Changes that overflowed inotify, or a first change
	// the buffer cannot hold, come back as no records at all, which tells the program to look at the directory again. The extended records,
	// FILE_NOTIFY_EXTENDED_INFORMATION, stand on 8-byte boundaries and tell what the file is by the time they are read; one gone by then
	// tells nothing but its name.
	std::vector<uint8_t> take(uint32_t capacity, bool extended)
	{
		const size_t header = extended ? 84 : 12, boundary = extended ? 8 : 4;
		std::vector<uint8_t> records;
		size_t last = 0;
		while (!overflowed && !changes.empty()) {
			const auto &[action, name] = changes.front();
			const size_t start = (records.size() + boundary - 1) / boundary * boundary, size = header + name.size() * 2;
			if (start + size > capacity)
				break;
			if (!records.empty())
				put32(records, last, uint32_t(start - last));
			records.resize(start + size, 0);
			put32(records, start + 4, action);
			if (extended)
				describe(std::span(records).subspan(start, header), name);
			put32(records, start + header - 4, uint32_t(name.size() * 2));
			std::memcpy(records.data() + start + header, name.data(), name.size() * 2);
			last = start;
			changes.pop_front();
		}
		if (overflowed || (records.empty() && !changes.empty())) {
			records.clear();
			changes.clear();
			overflowed = false;
		}
		return records;
	}

private:
	void add(uint32_t action, const std::filesystem::path &relative)
	{
		auto name = from_utf8(relative.string());
		std::replace(name.begin(), name.end(), u'/', u'\\');
		// A file written in several pieces is one change until the program has taken it.
		if (action == 3 && !changes.empty() && changes.back().first == 3 && changes.back().second == name)
			return;
		changes.emplace_back(action, std::move(name));
	}
	void describe(std::span<uint8_t> record, std::u16string name) const
	{
		std::replace(name.begin(), name.end(), u'\\', u'/');
		const auto path = root / to_utf8(name);
		struct stat metadata{}, parent{};
		const bool there = !::lstat(path.c_str(), &metadata);
		const uint64_t folder = ::stat(path.parent_path().c_str(), &parent) ? 0 : uint64_t(parent.st_ino);
		std::memcpy(record.data() + 72, &folder, 8);
		if (!there)
			return;
		const uint64_t words[] = {filetime(metadata.st_ctim), filetime(metadata.st_mtim), filetime(metadata.st_ctim), filetime(metadata.st_atim),
			uint64_t(metadata.st_blocks) * 512, S_ISDIR(metadata.st_mode) ? 0 : uint64_t(metadata.st_size)};
		std::memcpy(record.data() + 8, words, sizeof words);
		const uint32_t attributes = attributes_of(metadata, path);
		std::memcpy(record.data() + 56, &attributes, 4);
		const uint64_t file = metadata.st_ino;
		std::memcpy(record.data() + 64, &file, 8);
	}
	void flush_move()
	{
		if (moved)
			add(2, *moved);
		moved.reset();
	}
	static void put32(std::vector<uint8_t> &bytes, size_t at, uint32_t value) { std::memcpy(bytes.data() + at, &value, 4); }
	std::map<int, std::filesystem::path> folders;
	std::deque<std::pair<uint32_t, std::u16string>> changes;
	std::optional<std::filesystem::path> moved;
	uint32_t moved_cookie = 0;
	bool overflowed = false;
};

// ReadFile and WriteFile of a plain file served beside the turn (ApiCall::alone): a regular file opened for synchronous transfers, no
// OVERLAPPED, a count to report. Anything else (a pipe, a console, an overlapped handle, an error to report) is served in the turn. The
// file pointer moves only once the guest holds what was read, so a read that needs the turn after all is served again from where it began.
static std::shared_ptr<FileObject> plain_file(NativeObjects &objects, ApiCall &call, uint64_t *length = nullptr)
{
	if (call[4] || !call[3] || call.u32(2) > (16U << 20))
		throw ApiNeedsTurn{};
	auto file = std::dynamic_pointer_cast<FileObject>(objects.object_alone(call[0], 0));
	struct stat status{};
	if (!file || file->directory || (file->flags & 0x40000000U) || ::fstat(file->descriptor, &status) || !S_ISREG(status.st_mode))
		throw ApiNeedsTurn{};
	if (length)
		*length = uint64_t(status.st_size);
	return file;
}

// ---- COM ports on Linux serial devices (sandbox.conf "serial COM1<tab>/dev/ttyUSB0") ----

// The COM port a device name names ("COM1", "\\.\COM12"), upper case; empty for other names.
static std::u16string com_port_name(std::u16string_view name)
{
	for (const std::u16string_view prefix : {u"\\\\.\\", u"\\\\?\\", u"\\??\\"})
		if (name.starts_with(prefix))
			name.remove_prefix(prefix.size());
	if (name.size() < 4 || name.size() > 6 || !equal_fold(name.substr(0, 3), u"COM"))
		return {};
	for (const auto character : name.substr(3))
		if (character < u'0' || character > u'9')
			return {};
	std::u16string upper = u"COM";
	upper += name.substr(3);
	return upper;
}

static speed_t serial_speed(uint32_t baud)
{
	switch (baud) {
	case 110: return B110; case 300: return B300; case 600: return B600; case 1200: return B1200; case 2400: return B2400;
	case 4800: return B4800; case 19200: return B19200; case 38400: return B38400; case 57600: return B57600;
	case 115200: return B115200; case 230400: return B230400; default: return B9600;
	}
}

static uint32_t serial_baud(speed_t speed)
{
	switch (speed) {
	case B110: return 110; case B300: return 300; case B600: return 600; case B1200: return 1200; case B2400: return 2400;
	case B4800: return 4800; case B19200: return 19200; case B38400: return 38400; case B57600: return 57600;
	case B115200: return 115200; case B230400: return 230400; default: return 9600;
	}
}

// Bytes waiting to be read on a serial descriptor.
static uint32_t serial_waiting(int descriptor)
{
	int count = 0;
	return ::ioctl(descriptor, FIONREAD, &count) == 0 && count > 0 ? uint32_t(count) : 0;
}

// Reads what is there now, at most `size` bytes, without waiting (the descriptor is non-blocking).
static ssize_t serial_take(int descriptor, std::vector<uint8_t> &buffer, size_t size)
{
	buffer.resize(size);
	ssize_t count;
	do count = ::read(descriptor, buffer.data(), size); while (count < 0 && errno == EINTR);
	if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
		count = 0;
	if (count >= 0)
		buffer.resize(size_t(count));
	return count;
}

// Memory a transfer passes through, kept by its host thread: made anew for each it would be cleared and paged in every time, which costs a
// large transfer more than its copy. A larger piece than programs commonly move is given back when the transfer ends.
class TransferBuffer {
public:
	static constexpr size_t kept = 1 << 20;
	explicit TransferBuffer(size_t size)
	{
		thread_local std::unique_ptr<uint8_t[]> own;
		if (size > kept)
			large = std::make_unique_for_overwrite<uint8_t[]>(size);
		else if (!own)
			own = std::make_unique_for_overwrite<uint8_t[]>(kept);
		bytes = size > kept ? large.get() : own.get();
	}
	uint8_t *data() const { return bytes; }
private:
	std::unique_ptr<uint8_t[]> large;
	uint8_t *bytes = nullptr;
};

// Has the guest's own thread read or write a long piece at the file's position, with `transfer` held: the kernel copies the bytes between
// the file and the program's memory once. What the system call returned; nothing where the thread cannot, or the piece is short.
static std::optional<int64_t> long_transfer(FileObject &file, ApiCall &call, bool write, uint64_t address, size_t size)
{
	constexpr size_t least = 64 << 10;
	if (size < least)
		return std::nullopt;
	if (file.guest_descriptor < 0) {
		if (!call.process.memory_beside() || call.process.mode() != NativeMode::x64)
			return std::nullopt;
		auto &process = call.process;
		file.guest_descriptor = process.hand_descriptor(file.descriptor);
		file.drop_guest_descriptor = [&process](int descriptor) {
			try {
				process.drop_descriptor(descriptor);
			} catch (const std::runtime_error &) {
				// The guest is gone, and its descriptors with it.
			}
		};
	}
	return call.process.transfer_beside(write, file.guest_descriptor, address, size);
}

static void read_beside(NativeObjects &objects, ApiCall &call)
{
	uint64_t length = 0;
	const auto file = plain_file(objects, call, &length);
	if (!file->readable())
		throw ApiNeedsTurn{};
	const size_t size = call.u32(2);
	std::lock_guard lock(file->transfer);
	const off_t position = ::lseek(file->descriptor, 0, SEEK_CUR);
	if (position < 0)
		throw ApiNeedsTurn{};
	size_t count = 0;
	if (uint64_t(position) < length) {
		// Both descriptors are of one open file, whose position the read moved.
		const auto read = long_transfer(*file, call, false, call[1], size_t(std::min<uint64_t>(size, length - uint64_t(position))));
		count = size_t(std::max<int64_t>(read.value_or(0), 0));
	}
	// Below this a copy costs less than the pages of the file mapped for it.
	constexpr size_t mapped = 32 << 10;
	if (!count && size >= mapped && uint64_t(position) < length) {
		const size_t there = size_t(std::min<uint64_t>(size, length - uint64_t(position)));
		const auto *bytes = there >= mapped ? file->window.at(file->descriptor, uint64_t(position), there) : nullptr;
		if (bytes && call.process.copy_alone(call[1], bytes, there))
			count = there;
	}
	// The rest, and a read the window could not make, in pieces that stay in the processor's cache between the two copies.
	constexpr size_t piece = 256 << 10;
	const TransferBuffer buffer(piece);
	while (count < size) {
		const size_t wanted = std::min(piece, size - count);
		const auto got = ::pread(file->descriptor, buffer.data(), wanted, position + off_t(count));
		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0)
			throw ApiNeedsTurn{};
		call.write(call[1] + count, std::span<const uint8_t>(buffer.data(), size_t(got)));
		count += size_t(got);
		if (size_t(got) < wanted)
			break;
	}
	call.store<uint32_t>(call[3], uint32_t(count));
	::lseek(file->descriptor, position + off_t(count), SEEK_SET);
	call.ret(1);
}

static void write_beside(NativeObjects &objects, ApiCall &call)
{
	const auto file = plain_file(objects, call);
	if (!file->writable())
		throw ApiNeedsTurn{};
	const size_t size = call.u32(2);
	// The count is cleared first, as Windows does: once the bytes are written the call cannot be served again, and the count's word is
	// known to take a store. Bytes that hold the count's word are read before it is.
	const bool apart = call[3] >= call[1] + size || call[3] + 4 <= call[1];
	std::unique_lock lock(file->transfer, std::defer_lock);
	ssize_t count = 0;
	if (apart) {
		call.store<uint32_t>(call[3], 0);
		lock.lock();
		count = long_transfer(*file, call, true, call[1], size).value_or(0);
	}
	if (count <= 0) {
		const TransferBuffer buffer(size);
		call.read_into(call[1], buffer.data(), size);
		call.store<uint32_t>(call[3], 0);
		if (!lock)
			lock.lock();
		do count = ::write(file->descriptor, buffer.data(), size); while (count < 0 && errno == EINTR);
	}
	if (count < 0)
		throw ApiNeedsTurn{};
	try {
		call.store<uint32_t>(call[3], uint32_t(count));
	} catch (const ApiNeedsTurn &) {
		// The guest took the count's page away since the store above; the bytes stay written, as they would on Windows.
	}
	call.ret(1);
}

// SetFilePointer and SetFilePointerEx beside the turn: `answer` stores what the call reports, and when it needs the turn after all the
// pointer goes back to where it was, so the call is served again from there.
template<typename Answer> static void seek_beside(NativeObjects &objects, ApiCall &call, int64_t distance, uint32_t method, Answer answer)
{
	auto file = std::dynamic_pointer_cast<FileObject>(objects.object_alone(call[0], 0));
	if (!file || method > 2)
		throw ApiNeedsTurn{};
	std::lock_guard lock(file->transfer);
	const off_t before = ::lseek(file->descriptor, 0, SEEK_CUR);
	const off_t position = before < 0 ? -1 : ::lseek(file->descriptor, off_t(distance), method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);
	if (position < 0)
		throw ApiNeedsTurn{};
	try {
		answer(position);
	} catch (const ApiNeedsTurn &) {
		::lseek(file->descriptor, before, SEEK_SET);
		throw;
	}
}

// GetFileSize and GetFileSizeEx beside the turn: the size of a file the handle names, nothing for any other handle.
static int64_t size_beside(NativeObjects &objects, ApiCall &call)
{
	const auto file = std::dynamic_pointer_cast<FileObject>(objects.object_alone(call[0], 0));
	struct stat metadata{};
	if (!file || ::fstat(file->descriptor, &metadata))
		throw ApiNeedsTurn{};
	return metadata.st_size;
}

void register_file_api(ApiRegistry &registry, KernelContext &context)
{
	auto &paths = context.paths;
	auto &objects = context.objects;
	const auto file_of = [&](uint64_t handle) { return objects.object_as<FileObject>(handle); };

	// ReadFile on a COM port: the COMMTIMEOUTS decide when it returns. MAXDWORD/0/0 returns what is there; MAXDWORD/MAXDWORD/c returns as
	// soon as a byte is there, waiting up to c ms (.NET's "infinite" -2 waits without end); otherwise multiplier * size + constant ms
	// for the whole count, 0 meaning no limit. An overlapped handle that must wait completes later, from the reactor, when bytes come.
	const auto read_serial = [&](ApiCall &call, const std::shared_ptr<FileObject> &file) {
		const uint32_t wanted = call.u32(2);
		if (std::getenv("RAVEN_TRACE_SERIAL"))
			std::fprintf(stderr, "serial: ReadFile %u bytes, overlapped %d, waiting %u, timeouts %x/%x/%x\n", wanted, call[4] ? 1 : 0,
				serial_waiting(file->descriptor), file->serial->timeouts[0], file->serial->timeouts[1], file->serial->timeouts[2]);
		const uint64_t buffer = call[1], overlapped = call[4];
		const size_t width = call.pointer_width();
		const bool asynchronous = (file->flags & 0x40000000U) && overlapped;
		if (call[3]) call.store<uint32_t>(call[3], 0);
		else if (!overlapped) return call.fail(87);
		uint32_t timeouts[5];
		{
			std::lock_guard guard(file->serial->lock);
			std::memcpy(timeouts, file->serial->timeouts, sizeof timeouts);
		}
		constexpr uint32_t most = 0xFFFFFFFFU;
		const bool immediate = timeouts[0] == most && timeouts[1] == 0 && timeouts[2] == 0;
		const bool any = timeouts[0] == most && timeouts[1] == most && timeouts[2] && timeouts[2] != most;
		std::optional<std::chrono::steady_clock::time_point> deadline;
		if (any && timeouts[2] < 0xFFFFFFFEU)
			deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts[2]);
		else if (!any && !immediate)
			if (const uint64_t total = uint64_t(timeouts[1]) * wanted + timeouts[2])
				deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(total);
		auto got = std::make_shared<std::vector<uint8_t>>();
		const int descriptor = file->descriptor;
		const auto more = [descriptor, wanted, got] {
			std::vector<uint8_t> chunk;
			if (got->size() < wanted && serial_take(descriptor, chunk, wanted - got->size()) > 0)
				got->insert(got->end(), chunk.begin(), chunk.end());
		};
		const auto enough = [wanted, got, any] { return got->size() == wanted || (any && !got->empty()); };
		more();
		if (!immediate && !enough() && !asynchronous) {
			HostWait waiting;
			context.threads.block([&] { more(); return enough(); }, deadline, false, true);
		}
		if (immediate || enough() || !asynchronous) {
			call.write(buffer, *got);
			if (call[3]) call.store<uint32_t>(call[3], uint32_t(got->size()));
			if (asynchronous)
				complete_file_io(context, *file, overlapped, width, 0, got->size());
			else if (overlapped) {
				call.store_pointer(overlapped, 0);
				call.store_pointer(overlapped + width, got->size());
			}
			return call.ret(1);
		}
		call.store_pointer(overlapped, 0x103);
		call.store_pointer(overlapped + width, 0);
		std::weak_ptr<FileObject> handle = file;
		context.reactor->add([&context = context, handle, more, enough, got, buffer, overlapped, width]() {
			const auto file = handle.lock();
			if (!file) {
				return true;
			}
			more();
			if (!enough())
				return false;
			context.process.write_memory(buffer, *got);
			finish_pending_io(context, file->port, file->key, overlapped, width, 0, got->size());
			return true;
		}, descriptor, short(POLLIN));
		call.fail(997, 0);  // ERROR_IO_PENDING
	};
	// WriteFile on a COM port: all of it, waiting while the device's queue is full.
	const auto write_serial = [&](ApiCall &call, const std::shared_ptr<FileObject> &file) {
		const uint64_t overlapped = call[4];
		const size_t width = call.pointer_width();
		if (call[3]) call.store<uint32_t>(call[3], 0);
		else if (!overlapped) return call.fail(87);
		const auto bytes = call.read(call[1], call.u32(2));
		if (std::getenv("RAVEN_TRACE_SERIAL"))
			std::fprintf(stderr, "serial: WriteFile %zu bytes\n", bytes.size());
		size_t sent = 0;
		for (int stalls = 0; sent < bytes.size() && stalls < 200;) {
			const auto count = ::write(file->descriptor, bytes.data() + sent, bytes.size() - sent);
			if (count > 0) {
				sent += size_t(count);
				continue;
			}
			if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
				return call.fail(error_of(errno));
			pollfd ready{file->descriptor, POLLOUT, 0};
			::poll(&ready, 1, 10);
			stalls++;
		}
		if (call[3]) call.store<uint32_t>(call[3], uint32_t(sent));
		if (overlapped && (file->flags & 0x40000000U))
			complete_file_io(context, *file, overlapped, width, 0, sent);
		else if (overlapped) {
			call.store_pointer(overlapped, 0);
			call.store_pointer(overlapped + width, sent);
		}
		call.ret(1);
	};
	// Host errors become Windows last errors; a missing parent directory reads as path-not-found.
	const auto resolve = [&](ApiCall &call, std::u16string_view name) -> std::optional<NativePaths::Resolved> {
		const auto resolved = paths.resolve(name);
		if (!resolved)
			call.set_last_error(name.empty() ? 3 : 123);
		else if (resolved->denied) {
			call.set_last_error(5);
			return std::nullopt;
		}
		return resolved;
	};
	// A path the call is about to change: a host path granted only for reading refuses it.
	const auto resolve_change = [&, resolve](ApiCall &call, std::u16string_view name) -> std::optional<NativePaths::Resolved> {
		auto resolved = resolve(call, name);
		if (resolved && !resolved->writable) {
			sandbox().refuse(resolved->host, "change");
			call.set_last_error(5);
			return std::nullopt;
		}
		return resolved;
	};
	// No path at all is refused as an empty one: as a folder that is not there.
	const auto path_at = [](ApiCall &call, size_t index) { return call[index] ? call.wide(call[index]) : std::u16string(); };
	const auto missing = [&](const NativePaths::Resolved &resolved) { return resolved.parent_exists ? 2U : 3U; };
	// A relative link's target as Windows finds it: from the folder that really holds the link, with its ".." taken by name, and none
	// past the drive's root (MS-FSCC 2.1.2.4; "Creating Symbolic Links" on learn.microsoft.com). Kept that way, without "..": the host
	// would follow a link on the way before a ".." after it. Spelled as the host names it, since its lookup through the link does not
	// ignore case. None when it leaves the drives, a leading "\" among them.
	const auto relative_target = [&](const std::filesystem::path &folder, const std::u16string &text) -> std::optional<std::filesystem::path> {
		auto slashed = to_utf8(text);
		std::replace(slashed.begin(), slashed.end(), '\\', '/');
		if (!paths.in_drives(folder / slashed))
			return std::nullopt;
		const auto found = paths.resolve(paths.dos(folder) + u"\\" + text);
		return found && !found->denied ? std::optional(found->host) : std::nullopt;
	};

	// CreateFileW and CreateFile2 open the same way; each reads its own arguments, the security attributes among them.
	const auto create_file = [&, resolve, missing](ApiCall &call, const std::u16string &name, uint32_t access, uint32_t share, uint32_t disposition,
		uint32_t flags, uint64_t security) {
		if (open_pipe_client(context, call, name, access, flags, security) || open_mailslot(context, call, name, access, flags))
			return;
		call.ret(invalid_handle);
		if (disposition < 1 || disposition > 5) {
			call.set_last_error(87);
			return;
		}
		if (open_hid_device(context, call, name, access, flags, inheritable_handle(call, security)))
			return;
		if (NativePaths::device(name)) {
			if (const auto port = com_port_name(name); !port.empty()) {
				const auto device = sandbox().serial_device(port);
				if (device.empty()) {
					call.fail(2, invalid_handle);  // ERROR_FILE_NOT_FOUND: no such port, as on a machine without it
					return;
				}
				const int descriptor = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
				if (descriptor < 0) {
					call.fail(errno == EBUSY ? 5 : errno == ENOENT ? 2 : error_of(errno), invalid_handle);
					return;
				}
				// Raw bytes at 9600 8N1 until the program sets its own state.
				termios mode{};
				if (::tcgetattr(descriptor, &mode) == 0) {
					::cfmakeraw(&mode);
					mode.c_cflag |= CLOCAL | CREAD;
					::cfsetispeed(&mode, B9600);
					::cfsetospeed(&mode, B9600);
					::tcsetattr(descriptor, TCSANOW, &mode);
				}
				// A port opens with its queues empty, as Windows' serial driver starts them: nothing sent before the open is read.
				::tcflush(descriptor, TCIOFLUSH);
				if (std::getenv("RAVEN_TRACE_SERIAL"))
					std::fprintf(stderr, "serial: opened %s for %s, flags %x\n", device.c_str(), to_utf8(port).c_str(), flags);
				auto file = std::make_shared<FileObject>(descriptor, access, false, device, port, flags);
				file->serial = std::make_shared<SerialPort>();
				const auto made = objects.add_object(file);
				if (!made.status && inheritable_handle(call, security))
					objects.set_inherit(made.value, true);
				call.ret(made.status ? invalid_handle : made.value);
				if (!made.status)
					call.set_last_error(0);
				return;
			}
			if (open_console_device(context, call, name, access, inheritable_handle(call, security)))
				return;
			const int descriptor = ::open("/dev/null", O_RDWR | O_CLOEXEC);
			const auto made = objects.add_object(std::make_shared<FileObject>(descriptor, access, false, "/dev/null", u"NUL", 0));
			{ if (!made.status && inheritable_handle(call, security)) objects.set_inherit(made.value, true); call.ret(made.status ? invalid_handle : made.value); }
			return;
		}
		auto resolved = resolve(call, name);
		if (!resolved)
			return;
		const bool want_write = access & (0x40000000U | 0x10000000U | 0x2U | 0x4U | 0x10000U);
		const bool want_read = access & (0x80000000U | 0x10000000U | 0x1U);
		if (!resolved->writable && (want_write || disposition != 3 || (flags & 0x04000000U))) {
			sandbox().refuse(resolved->host, "change");
			call.set_last_error(5);
			return;
		}
		// FILE_FLAG_OPEN_REPARSE_POINT opens a link itself, not what it points to, which may be gone.
		struct stat own{};
		const bool link = (flags & 0x00200000U) && (disposition == 3 || disposition == 4) && resolved->exists &&
			!::lstat(resolved->host.c_str(), &own) && S_ISLNK(own.st_mode);
		// An installed program changes a file it does not own in its layer: the file is copied there first, unless it is about to be
		// emptied. A link is copied as a link.
		std::error_code folder_error;
		if ((want_write || (access & 0x100U) || disposition != 3 || (flags & 0x04000000U)) && resolved->parent_exists &&
			!(resolved->exists && !link && std::filesystem::is_directory(resolved->host, folder_error)) &&
			!paths.prepare_change(*resolved, disposition != 2 && disposition != 5)) {
			call.set_last_error(5);
			return;
		}
		if (link) {
			const int descriptor = open_host(resolved->host, O_PATH | O_NOFOLLOW);
			if (descriptor < 0) {
				call.set_last_error(error_of(errno));
				return;
			}
			std::error_code target_error;
			auto object = std::make_shared<FileObject>(descriptor, access, std::filesystem::is_directory(resolved->host, target_error),
				resolved->host, paths.full(name), flags);
			object->link = true;
			const auto made = objects.add_object(object);
			{ if (!made.status && inheritable_handle(call, security)) objects.set_inherit(made.value, true); call.ret(made.status ? invalid_handle : made.value); }
			return;
		}
		struct stat metadata{};
		const bool exists = resolved->exists && !::stat(resolved->host.c_str(), &metadata);
		if (exists && S_ISDIR(metadata.st_mode)) {
			if (!(flags & 0x02000000U) || disposition == 1 || disposition == 2 || disposition == 5) {
				call.set_last_error(disposition == 1 ? 80 : 5);
				return;
			}
			int descriptor = open_host(resolved->host, O_RDONLY | O_DIRECTORY);
			// A runtime started inside another one's confinement opens host folders inside it, so it cannot open a folder the program only
			// passes through on the way to a grant: the handle then serves reading the folder's metadata alone, as a stat of it needs
			// (FILE_READ_ATTRIBUTES, FILE_READ_EA, FILE_TRAVERSE, READ_CONTROL, SYNCHRONIZE), and MAXIMUM_ALLOWED gets these.
			// shortcut: such a runtime still cannot list the folder, nor reach a folder granted after it started; broker through the
			// outermost runtime when a program needs that.
			constexpr uint32_t read_metadata = 0x001200a8U, maximum_allowed = 0x02000000U;
			if (descriptor < 0 && errno == EACCES && !(access & ~(read_metadata | maximum_allowed)) &&
				sandbox().access(resolved->host) == Sandbox::Access::traverse) {
				descriptor = ::open(resolved->host.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
				// The folder opened must still be one the program passes through, whatever a link swapped meanwhile, as the broker checks.
				// A name that cannot be read fails too: access() of an empty path is traverse.
				if (descriptor >= 0) {
					std::error_code unnamed;
					const auto real = std::filesystem::read_symlink("/proc/self/fd/" + std::to_string(descriptor), unnamed);
					if (unnamed || sandbox().access(real) != Sandbox::Access::traverse) {
						::close(descriptor);
						descriptor = -1;
						errno = EACCES;
					}
				}
				if (access & maximum_allowed)
					access = read_metadata;
			}
			if (descriptor < 0) {
				call.set_last_error(error_of(errno));
				return;
			}
			const auto made = objects.add_object(std::make_shared<FileObject>(descriptor, access, true, resolved->host, paths.full(name), flags));
			{ if (!made.status && inheritable_handle(call, security)) objects.set_inherit(made.value, true); call.ret(made.status ? invalid_handle : made.value); }
			return;
		}
		int mode = want_read && want_write ? O_RDWR : want_write ? O_WRONLY : O_RDONLY;
		// FILE_APPEND_DATA without a right to write at a position means every write goes to the end of the file.
		if ((access & 0x4U) && !(access & (0x40000000U | 0x10000000U | 0x2U)))
			mode |= O_APPEND;
		if (disposition == 1) {
			if (exists) {
				call.set_last_error(80);
				return;
			}
			mode |= O_CREAT | O_EXCL;
		} else if (disposition == 2) {
			mode |= O_CREAT;
		} else if (disposition == 4) {
			mode |= O_CREAT;
		} else if (disposition == 5) {
			if (!want_write) {
				call.set_last_error(87);
				return;
			}
			if (!exists) {
				call.set_last_error(missing(*resolved));
				return;
			}
		} else if (!exists) {
			call.set_last_error(missing(*resolved));
			return;
		}
		if (!exists && !resolved->parent_exists) {
			call.set_last_error(3);
			return;
		}
		const int descriptor = open_host(resolved->host, mode, 0666);
		if (descriptor < 0) {
			call.set_last_error(error_of(errno, !resolved->parent_exists));
			return;
		}
		int holder = -1;
		if (!share_file(descriptor, FileUse::of_access(access, flags), FileUse::of_share(share), holder)) {
			if (holder >= 0)
				::close(holder);
			::close(descriptor);
			call.set_last_error(32);
			return;
		}
		// CREATE_ALWAYS and OPEN_ALWAYS report an existing file through a successful call with ERROR_ALREADY_EXISTS.
		call.set_last_error(exists && (disposition == 2 || disposition == 4) ? 183 : 0);
		// Emptied once it is known that nobody else holds on to it.
		if ((disposition == 2 || disposition == 5) && exists && ::ftruncate(descriptor, 0))
			::truncate(resolved->host.c_str(), 0);
		if (!exists) {
			keep_created_security(call, paths, name, security);
			if (flags & (attribute_hidden | attribute_system))
				keep_file_attributes(resolved->host, false, flags);
		}
		auto opened = std::make_shared<FileObject>(descriptor, access, false, resolved->host, paths.full(name), flags);
		opened->share_descriptor = holder;
		const auto made = objects.add_object(std::move(opened));
		{ if (!made.status && inheritable_handle(call, security)) objects.set_inherit(made.value, true); call.ret(made.status ? invalid_handle : made.value); }
	};
	registry.add("CreateFileW", 7, [create_file](ApiCall &call) {
		create_file(call, call.wide(call[0]), call.u32(1), call.u32(2), call.u32(4), call.u32(5), optional_argument(call, 3));
	});
	// The extended parameters hold the attributes, the flags and the quality-of-service bits that CreateFileW takes in one word, and the
	// security attributes.
	registry.add("CreateFile2", 5, [create_file](ApiCall &call) {
		uint32_t flags = 0;
		uint64_t security = 0;
		if (call[4]) {
			flags = call.load<uint32_t>(call[4] + 4) | call.load<uint32_t>(call[4] + 8) | call.load<uint32_t>(call[4] + 12);
			security = call.pointer_width() == 8 ? call.load<uint64_t>(call[4] + 16) : call.load<uint32_t>(call[4] + 16);
		}
		create_file(call, call.wide(call[0]), call.u32(1), call.u32(2), call.u32(3), flags, security);
	});
	// A file opened again through a handle to it, with its own access, sharing and flags: the new handle names the same file.
	registry.add("ReOpenFile", 4, [create_file, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		if (!file) {
			call.ret(invalid_handle);
			call.set_last_error(6);
			return;
		}
		create_file(call, file->dos_path, call.u32(1), call.u32(2), 3, call.u32(3), 0);
	});
	// A file by its identifier on the volume a handle lies on. FILE_ID_DESCRIPTOR holds its size, the kind of identifier and, from its
	// eighth byte, a FileId of 8 bytes or an ExtendedFileId of 16 whose high half is zero here; no file has an ObjectId.
	registry.add("OpenFileById", 6, [&, create_file, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		if (!file || !call[1]) {
			call.fail(file ? 87 : 6, invalid_handle);
			return;
		}
		const uint32_t kind = call.load<uint32_t>(call[1] + 4);
		if (call.load<uint32_t>(call[1]) < 24 || (kind != 0 && kind != 2)) {
			call.fail(kind == 1 ? 2 : 87, invalid_handle);
			return;
		}
		const uint64_t identifier = call.load<uint64_t>(call[1] + 8);
		struct stat about{};
		const auto place = paths.full(file->dos_path);
		if (place.size() < 2 || (kind == 2 && call.load<uint64_t>(call[1] + 16)) || ::fstat(file->descriptor, &about)) {
			call.fail(87, invalid_handle);
			return;
		}
		const auto names = names_of_file(paths, char16_t(place[0] & ~0x20), uint64_t(about.st_dev), identifier, false);
		// STATUS_INVALID_PARAMETER is what NTFS answers for an identifier no file has.
		if (names.empty()) {
			call.fail(87, invalid_handle);
			return;
		}
		create_file(call, paths.dos(names[0]), call.u32(2), call.u32(3), 3, call.u32(5), call[4]);
	});
	registry.add("ReadFile", 5, [&, resolve, missing, file_of, read_serial](ApiCall &call) {
		if (call.alone) {
			read_beside(objects, call);
			return;
		}
		if (transfer_pipe(context, call, true) || transfer_mailslot(context, call, true) || read_console_file(context, call))
			return;
		// The standard handles inherited from the host read straight from their descriptors. A pipe or a socket waits for its data with
		// the runtime given up, as the program's other threads go on meanwhile.
		if (!file_of(call[0])) {
			struct stat kind{};
			if (const int descriptor = objects.descriptor(call[0]);
				descriptor >= 0 && !::fstat(descriptor, &kind) && (S_ISFIFO(kind.st_mode) || S_ISSOCK(kind.st_mode)))
				context.threads.wait_descriptor(descriptor, POLLIN, std::nullopt);
			std::vector<uint8_t> buffer(std::min<uint32_t>(call.u32(2), 1 << 20));
			const auto result = objects.read_file(call[0], buffer);
			if (!result.status && !call[4]) {
				call.write(call[1], std::span<const uint8_t>(buffer.data(), size_t(result.value)));
				if (call[3]) call.store<uint32_t>(call[3], uint32_t(result.value));
				call.ret(1);
				return;
			}
		}
		const auto file = file_of(call[0]);
		if (!file || file->directory || !file->readable()) {
			call.fail(file && file->directory ? 5 : file ? 5 : 6);
			return;
		}
		if (file->serial) {
			read_serial(call, file);
			return;
		}
		if (file->hid) {
			read_hid_report(context, call, file);
			return;
		}
		if (call[3]) call.store<uint32_t>(call[3], 0);
		else if (!call[4]) {
			call.fail(87);
			return;
		}
		std::vector<uint8_t> buffer(call.u32(2));
		ssize_t count;
		if (call[4]) {
			// An OVERLAPPED offset applies to synchronous handles too, and moves their file pointer after the transfer.
			const auto offset = call.load<uint64_t>(call[4] + 2 * call.pointer_width());
			std::lock_guard lock(file->transfer);
			count = ::pread(file->descriptor, buffer.data(), buffer.size(), off_t(offset));
			if (count >= 0 && !(file->flags & 0x40000000U))
				::lseek(file->descriptor, off_t(offset + uint64_t(count)), SEEK_SET);
		} else {
			std::lock_guard lock(file->transfer);
			do count = ::read(file->descriptor, buffer.data(), buffer.size()); while (count < 0 && errno == EINTR);
		}
		if (count < 0) {
			call.fail(error_of(errno));
			return;
		}
		call.write(call[1], std::span<const uint8_t>(buffer.data(), size_t(count)));
		if (std::getenv("RAVEN_TRACE_IO")) std::fprintf(stderr, "read %llx asked %x got %zd\n", static_cast<unsigned long long>(call[0]), call.u32(2), count);
		if (call[3]) call.store<uint32_t>(call[3], uint32_t(count));
		if (call[4] && (file->flags & 0x40000000U)) {
			complete_file_io(context, *file, call[4], call.pointer_width(), 0, uint64_t(count));
		} else if (call[4]) {
			call.store_pointer(call[4], 0);
			call.store_pointer(call[4] + call.pointer_width(), uint64_t(count));
		}
		call.ret(1);
	});
	registry.add("WriteFile", 5, [&, resolve, missing, file_of, write_serial](ApiCall &call) {
		if (call.alone) {
			write_beside(objects, call);
			return;
		}
		if (transfer_pipe(context, call, false) || transfer_mailslot(context, call, false))
			return;
		const auto file = file_of(call[0]);
		if (!file || file->directory || !file->writable()) {
			call.fail(file ? 5 : 6);
			return;
		}
		if (file->serial) {
			write_serial(call, file);
			return;
		}
		if (file->hid) {
			write_hid_report(context, call, file);
			return;
		}
		if (call[3]) call.store<uint32_t>(call[3], 0);
		else if (!call[4]) {
			call.fail(87);
			return;
		}
		const auto bytes = call.read(call[1], call.u32(2));
		ssize_t count;
		if (call[4]) {
			const auto offset = call.load<uint64_t>(call[4] + 2 * call.pointer_width());
			std::lock_guard lock(file->transfer);
			count = offset == UINT64_MAX ? ::write(file->descriptor, bytes.data(), bytes.size())
				: ::pwrite(file->descriptor, bytes.data(), bytes.size(), off_t(offset));
			if (count >= 0 && offset != UINT64_MAX && !(file->flags & 0x40000000U))
				::lseek(file->descriptor, off_t(offset + uint64_t(count)), SEEK_SET);
		} else if (::isatty(file->descriptor)) {
			count = TerminalConsole::instance().write_text(file->descriptor, std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size())) ?
				ssize_t(bytes.size()) : -1;
		} else {
			std::lock_guard lock(file->transfer);
			do count = ::write(file->descriptor, bytes.data(), bytes.size()); while (count < 0 && errno == EINTR);
		}
		if (count < 0) {
			call.fail(error_of(errno));
			return;
		}
		if (call[3]) call.store<uint32_t>(call[3], uint32_t(count));
		if (call[4] && (file->flags & 0x40000000U)) {
			complete_file_io(context, *file, call[4], call.pointer_width(), 0, uint64_t(count));
		} else if (call[4]) {
			call.store_pointer(call[4], 0);
			call.store_pointer(call[4] + call.pointer_width(), uint64_t(count));
		}
		call.ret(1);
	});
	// ReadFileScatter and WriteFileGather(file, segments, count, reserved, overlapped): whole pages of a file, each at the address its
	// segment gives in eight bytes for both widths.
	for (const bool reading : {true, false})
		registry.add(reading ? "ReadFileScatter" : "WriteFileGather", 5, [&context, file_of, reading](ApiCall &call) {
			constexpr uint32_t page = 4096, no_buffering = 0x20000000, overlapped_flag = 0x40000000, segment_size = 8;
			constexpr uint32_t error_access_denied = 5, error_invalid_handle = 6, error_end_of_file = 38, error_invalid_parameter = 87, error_io_pending = 997;
			const auto file = file_of(call[0]);
			if (!file || file->directory || !(reading ? file->readable() : file->writable()))
				return call.fail(file ? error_access_denied : error_invalid_handle);
			if (!call[1] || !call[4] || !(file->flags & no_buffering) || !(file->flags & overlapped_flag))
				return call.fail(error_invalid_parameter);
			const size_t width = call.pointer_width();
			auto offset = call.load<uint64_t>(call[4] + 2 * width);
			uint64_t moved = 0;
			for (uint32_t left = call.u32(2), index = 0; left; ++index) {
				const auto address = call.load<uint64_t>(call[1] + uint64_t(index) * segment_size);
				const uint32_t size = std::min(left, page);
				std::vector<uint8_t> bytes = reading ? std::vector<uint8_t>(size) : call.read(address, size);
				const auto count = reading ? ::pread(file->descriptor, bytes.data(), size, off_t(offset)) : ::pwrite(file->descriptor, bytes.data(), size, off_t(offset));
				if (count < 0)
					return call.fail(error_of(errno));
				if (reading)
					call.write(address, std::span<const uint8_t>(bytes.data(), size_t(count)));
				moved += uint64_t(count);
				offset += uint64_t(count);
				left -= size;
				if (uint64_t(count) < size)
					break;
			}
			if (reading && call.u32(2) && !moved)
				return call.fail(error_end_of_file);
			complete_file_io(context, *file, call[4], width, 0, moved);
			call.fail(error_io_pending);
		});
	// The completion forms: the transfer is done at once and the routine runs as an APC of the calling thread at its next alertable wait,
	// with the error, the byte count and the OVERLAPPED. A transfer that fails at once queues nothing.
	const auto transfer_ex = [&registry, &context](ApiCall &call, const char *name) {
		const auto transfer = registry.find(name);
		ApiCall inner(call.process, call.environment, {call[0], call[1], call[2], 0, call[3]});
		transfer->second(inner);
		if (!inner.result) {
			call.ret(0);
			return;
		}
		const auto bytes = call.load_pointer(call[3] + call.pointer_width());
		context.threads.queue_apc(context.threads.current(), {call[4], 0, {0, bytes, call[3]}});
		call.set_last_error(0);
		call.ret(1);
	};
	registry.add("ReadFileEx", 5, [transfer_ex](ApiCall &call) { transfer_ex(call, "ReadFile"); });
	registry.add("WriteFileEx", 5, [transfer_ex](ApiCall &call) { transfer_ex(call, "WriteFile"); });
	// The native transfers: ReadFile or WriteFile does the work, with an OVERLAPPED that carries the offset when the caller names one,
	// and the outcome goes to the IO_STATUS_BLOCK as an NTSTATUS. An offset of -1 writes at the end of the file; -2 or none, at the file
	// pointer. A pipe answers with its own transfers, which may stay pending until the event the caller named is set.
	const auto native_transfer = [&registry, &context, file_of](ApiCall &call, bool reading) {
		if (native_pipe_transfer(context, call, reading))
			return;
		const auto write = registry.find(reading ? "ReadFile" : "WriteFile");
		if (!write || !call[4]) {
			call.ret(0xc000000dU);
			return;
		}
		const size_t width = call.pointer_width();
		uint64_t offset = UINT64_MAX;
		if (call[7]) {
			const auto requested = call.load<int64_t>(call[7]);
			if (requested == -1 && !reading) {
				const auto file = file_of(call[0]);
				offset = file ? uint64_t(::lseek(file->descriptor, 0, SEEK_END)) : UINT64_MAX;
			} else if (requested >= 0) {
				offset = uint64_t(requested);
			}
		}
		const uint64_t scratch = call.process.map_memory(4096, PROT_READ | PROT_WRITE);
		struct Unmap {
			NativeProcess &process;
			uint64_t address;
			~Unmap() { try { process.unmap_memory(address); } catch (...) {} }
		} unmap{call.process, scratch};
		const uint64_t written = scratch, overlapped = scratch + 64;
		call.store<uint32_t>(written, 0);
		// The OVERLAPPED: status and count words, then the offset, then the event, which stays empty.
		std::vector<uint8_t> block(width * 3 + 8);
		std::memcpy(block.data() + 2 * width, &offset, 8);
		call.write(overlapped, block);
		const bool positioned = offset != UINT64_MAX;
		ApiCall inner(call.process, call.environment, {call[0], call[5], call[6], positioned ? 0 : written, positioned ? overlapped : 0});
		const uint32_t before = call.last_error();
		write->second(inner);
		const uint64_t count = positioned ? call.load_pointer(overlapped + width) : call.load<uint32_t>(written);
		uint32_t status = 0;
		if (!inner.result) {
			status = status_from_error(call.last_error());
			call.set_last_error(before);
		}
		call.store_pointer(call[4], status);
		call.store_pointer(call[4] + width, inner.result ? count : 0);
		if (call[1] && inner.result)
			if (const auto set = registry.find("SetEvent")) {
				ApiCall signal(call.process, call.environment, {call[1]});
				set->second(signal);
			}
		call.ret(status);
	};
	registry.add("NtWriteFile", 9, [native_transfer](ApiCall &call) { native_transfer(call, false); });
	registry.add("NtReadFile", 9, [native_transfer](ApiCall &call) { native_transfer(call, true); });
	const auto query_directory = [&objects, &paths, file_of](ApiCall &call) {
		try {
			if (!call[4]) { call.ret(0xc000000dU); return; }
			const auto finish = [&](uint32_t status, size_t count = 0) {
				call.store_pointer(call[4], status);
				call.store_pointer(call[4] + call.pointer_width(), count);
				call.ret(status);
			};
			finish(0);
			const auto file = file_of(call[0]);
			if (!file) { finish(0xc0000008U); return; }
			if (!file->directory) { finish(0xc0000103U); return; }
			if (!(objects.access_of(call[0]) & (0x80000000U | 0x10000000U | 1U))) { finish(0xc0000022U); return; }
			if (call[1] || call[2] || call[3] || file->port) { finish(0xc00000bbU); return; }
			const auto information = call.u32(7), capacity = call.u32(6);
			// The record classes: directory (1), full (2), both (3), names (12), and the full (38), both (37) and extended (60) ones that
			// add the file's identifier. Each record's fixed part ends where its name begins.
			const size_t header = information == 1 ? 64 : information == 2 ? 68 : information == 3 ? 94 : information == 12 ? 12 :
				information == 37 ? 104 : information == 38 ? 80 : information == 60 ? 88 : 0;
			if (!header) { finish(0xc0000003U); return; }
			if (capacity < header) { finish(0xc0000023U); return; }
			if (!call[5]) { finish(0xc0000005U); return; }
			std::lock_guard lock(file->directory_mutex);
			const bool first = !file->directory_scan;
			if (first) {
				std::u16string pattern = u"*";
				if (call[9]) {
					const auto length = call.load<uint16_t>(call[9]);
					if ((length & 1) || length > call.load<uint16_t>(call[9] + 2)) { finish(0xc000000dU); return; }
					const auto bytes = call.read(call.load_pointer(call[9] + call.pointer_width()), length);
					pattern.resize(length / 2);
					if (length) std::memcpy(pattern.data(), bytes.data(), length);
					if (pattern.find_first_of(u"\\/:") != pattern.npos) { finish(0xc000000dU); return; }
				}
				const int descriptor = ::openat(file->descriptor, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
				if (descriptor < 0) { finish(errno == EACCES ? 0xc0000022U : 0xc0000001U); return; }
				DIR *stream = ::fdopendir(descriptor);
				if (!stream) { ::close(descriptor); finish(0xc000009aU); return; }
				struct CloseDirectory { DIR *stream; ~CloseDirectory() { ::closedir(stream); } } close{stream};
				auto scan = std::make_shared<FindObject>();
				const auto found = paths.entries(file->path, stream, [&](std::u16string_view name) { return wildcard(pattern, name); });
				if (!found) { finish(0xc0000001U); return; }
				for (const auto &[name, host] : *found) {
					struct stat metadata{};
					if (::stat(host.c_str(), &metadata))
						continue;
					scan->entries.push_back({name, attributes_of(metadata, host), filetime(metadata.st_ctim),
						filetime(metadata.st_atim), filetime(metadata.st_mtim), S_ISDIR(metadata.st_mode) ? 0 : uint64_t(metadata.st_size),
						uint64_t(metadata.st_blocks) * 512, uint64_t(metadata.st_ino)});
				}
				file->directory_pattern = std::move(pattern);
				file->directory_scan = std::move(scan);
			}
			const auto &scan = file->directory_scan;
			// ReturnSingleEntry and RestartScan are BOOLEANs: only the low byte of their argument words is set by the caller.
			size_t next = uint8_t(call[10]) ? 0 : scan->next;
			if (next == scan->entries.size()) { finish(first ? 0xc000000fU : 0x80000006U); return; }
			std::vector<uint8_t> bytes;
			size_t previous = 0;
			uint32_t status = 0;
			while (next < scan->entries.size()) {
				const auto &entry = scan->entries[next];
				const size_t start = bytes.empty() ? 0 : (bytes.size() + 7) & ~size_t(7);
				const size_t size = header + entry.name.size() * 2;
				if (start + size > capacity && (!bytes.empty() || !first)) break;
				const size_t copied = std::min(size, capacity - start);
				bytes.resize(start + copied);
				if (start) put32(bytes, previous, uint32_t(start - previous));
				put32(bytes, start + (information == 12 ? 8 : 60), uint32_t(entry.name.size() * 2));
				if (information != 12) {
					put64(bytes, start + 8, entry.creation);
					put64(bytes, start + 16, entry.access);
					put64(bytes, start + 24, entry.write);
					put64(bytes, start + 32, entry.creation);
					put64(bytes, start + 40, entry.size);
					put64(bytes, start + 48, entry.allocation);
					put32(bytes, start + 56, entry.attributes);
				}
				if (information == 37)
					put64(bytes, start + 96, entry.id);
				else if (information == 38 || information == 60)
					put64(bytes, start + 72, entry.id);
				std::memcpy(bytes.data() + start + header, entry.name.data(), copied - header);
				if (copied < size) { status = 0x80000005U; break; }
				++next;
				previous = start;
				if (uint8_t(call[8])) break;
			}
			call.write(call[5], bytes);
			finish(status, bytes.size());
			scan->next = next;
		} catch (const ApiFault &) { call.ret(0xc0000005U); }
	};
	registry.add("NtQueryDirectoryFile", 11, query_directory);
	registry.add("ZwQueryDirectoryFile", 11, query_directory);
	// Device control reaches the AFD endpoint's readiness poll (which libuv and mio use to poll sockets); no other device takes
	// requests, and STATUS_INVALID_DEVICE_REQUEST tells a caller to do without.
	registry.add("NtDeviceIoControlFile", 10, [&context](ApiCall &call) {
		if (!afd_device_control(context, call))
			call.ret(0xc0000010U);
	});
	// NtCreateFile and NtOpenFile: the object name (relative to a directory handle when one is given) becomes a Win32 path, and the
	// disposition and options become CreateFileW's, as the NtCreateFile documentation pairs them; a directory is made first when one
	// is asked to be created. \Device\Afd names open an AFD endpoint. The IO_STATUS_BLOCK says what happened to the file.
	const auto native_create = [&registry, &context, file_of](ApiCall &call, uint32_t access, uint64_t attributes_block, uint64_t status_block,
		uint32_t file_attributes, uint32_t share, uint32_t disposition, uint32_t options) -> uint32_t {
		const size_t width = call.pointer_width();
		if (!call[0] || !attributes_block || !status_block)
			return 0xc000000dU;
		const uint64_t root = call.load_pointer(attributes_block + width), name_block = call.load_pointer(attributes_block + 2 * width);
		if (!name_block)
			return 0xc0000033U;
		const uint16_t length = call.load<uint16_t>(name_block);
		std::u16string name(length / 2, u'\0');
		if (length) {
			const auto bytes = call.read(call.load_pointer(name_block + width), length);
			std::memcpy(name.data(), bytes.data(), length);
		}
		const auto set_status = [&](uint32_t status, uint64_t information) {
			call.store_pointer(status_block, status);
			call.store_pointer(status_block + width, information);
		};
		if (!root && equal_fold(std::u16string_view(name).substr(0, std::min<size_t>(name.size(), 11)), u"\\Device\\Afd") &&
			(name.size() == 11 || name[11] == u'\\')) {
			const auto made = context.objects.add_object(make_afd_endpoint());
			if (made.status)
				return made.status;
			call.store_pointer(call[0], made.value);
			set_status(0, 1);
			return 0;
		}
		std::u16string path;
		if (const auto pipe = pipe_object_name(context, call, attributes_block)) {
			if (pipe->empty()) {
				const auto made = context.objects.add_object(std::make_shared<PipeDirectory>());
				if (made.status)
					return made.status;
				call.store_pointer(call[0], made.value);
				set_status(0, 1);
				return 0;
			}
			path = u"\\\\.\\pipe\\" + *pipe;
		} else if (root) {
			const auto directory = file_of(root);
			if (!directory || !directory->directory)
				return 0xc0000008U;
			path = directory->dos_path + (name.empty() ? u"" : u"\\" + name);
		} else if (name.starts_with(u"\\??\\UNC\\") || name.starts_with(u"\\DosDevices\\UNC\\")) {
			path = u"\\" + name.substr(name.find(u"UNC\\") + 3);
		} else if (name.starts_with(u"\\??\\")) {
			path = name.substr(4);
		} else if (name.starts_with(u"\\DosDevices\\")) {
			path = name.substr(12);
		} else {
			return 0xc000003bU;
		}
		// A name with a zero in it is no file's; its folder is looked for first.
		if (const size_t zero = path.find(u'\0'); zero != path.npos) {
			const size_t end = path.rfind(u'\\', zero);
			const auto folder = context.paths.resolve(path.substr(0, end == path.npos ? 0 : end));
			std::error_code failure;
			return folder && std::filesystem::is_directory(folder->host, failure) ? 0xc0000033U : 0xc000003aU;
		}
		constexpr uint32_t directory_file = 0x1, write_through = 0x2, sequential_only = 0x4, no_buffering = 0x8, synchronous_alert = 0x10,
			synchronous_nonalert = 0x20, non_directory_file = 0x40, random_access = 0x800, delete_on_close = 0x1000, open_reparse_point = 0x200000;
		// FILE_SUPERSEDE, FILE_OPEN, FILE_CREATE, FILE_OPEN_IF, FILE_OVERWRITE, FILE_OVERWRITE_IF.
		static constexpr uint32_t dispositions[] = {2, 3, 1, 4, 5, 2};
		if (disposition > 5)
			return 0xc000000dU;
		if ((options & directory_file) && (options & non_directory_file))
			return 0xc000000dU;
		const auto run = [&](const char *function, std::initializer_list<uint64_t> words) {
			const auto handler = registry.find(function);
			if (!handler) {
				call.set_last_error(120);
				return uint64_t(0);
			}
			ApiCall inner(call.process, call.environment, std::vector<uint64_t>(words));
			handler->second(inner);
			return inner.result;
		};
		const size_t bytes = (path.size() + 1) * 2;
		const uint64_t text = call.process.map_memory((bytes + 4095) & ~size_t(4095), PROT_READ | PROT_WRITE);
		struct Unmap {
			NativeProcess &process;
			uint64_t address;
			~Unmap() { try { process.unmap_memory(address); } catch (...) {} }
		} unmap{call.process, text};
		call.put_wide(text, path, path.size() + 1);
		const uint32_t before = call.last_error();
		bool created = false;
		if ((options & directory_file) && (disposition == 2 || disposition == 3)) {
			if (run("CreateDirectoryW", {text, 0}))
				created = true;
			else if (disposition == 2 || call.last_error() != 183)
				goto failed;
		}
		{
			uint32_t flags = (file_attributes & 0x7fa7) | 0x02000000U;
			if (options & write_through) flags |= 0x80000000U;
			if (options & sequential_only) flags |= 0x08000000U;
			if (options & no_buffering) flags |= 0x20000000U;
			if (options & random_access) flags |= 0x10000000U;
			if (options & delete_on_close) flags |= 0x04000000U;
			if (options & open_reparse_point) flags |= 0x00200000U;
			if (!(options & (synchronous_alert | synchronous_nonalert))) flags |= 0x40000000U;
			const uint32_t win32 = (options & directory_file) && (disposition == 2 || disposition == 3) ? 3 : dispositions[disposition];
			call.set_last_error(0);
			const uint64_t handle = run("CreateFileW", {text, access, share, 0, win32, flags, 0});
			if (handle == UINT64_MAX || !handle)
				goto failed;
			const bool existed = call.last_error() == 183;
			const auto file = file_of(handle);
			if (file && (options & directory_file) && !file->directory) {
				context.objects.close(handle);
				call.set_last_error(before);
				return 0xc0000103U;
			}
			if (file && (options & non_directory_file) && file->directory) {
				context.objects.close(handle);
				call.set_last_error(before);
				return 0xc00000baU;
			}
			// FILE_SUPERSEDED 0, FILE_OPENED 1, FILE_CREATED 2, FILE_OVERWRITTEN 3.
			uint64_t information = 1;
			switch (disposition) {
			case 0: information = existed ? 0 : 2; break;
			case 2: information = 2; break;
			case 3: information = (options & directory_file) ? (created ? 2 : 1) : (existed ? 1 : 2); break;
			case 4: information = 3; break;
			case 5: information = existed ? 3 : 2; break;
			}
			// OBJ_INHERIT.
			if (call.load<uint32_t>(attributes_block + 3 * width) & 2)
				context.objects.set_inherit(handle, true);
			call.store_pointer(call[0], handle);
			set_status(0, information);
			call.set_last_error(before);
			return 0;
		}
	failed:
		const uint32_t error = call.last_error();
		call.set_last_error(before);
		return status_from_error(error);
	};
	registry.add("NtCreateFile", 11, [native_create](ApiCall &call) {
		call.ret(native_create(call, call.u32(1), call[2], call[3], call.u32(5), call.u32(6), call.u32(7), call.u32(8)));
	});
	registry.add("NtOpenFile", 6, [native_create](ApiCall &call) {
		call.ret(native_create(call, call.u32(1), call[2], call[3], 0, call.u32(4), 1, call.u32(5)));
	});
	// No file is encrypted: decrypting one that exists has nothing to do, and encryption is not offered.
	const auto decrypt = [&, resolve](ApiCall &call, bool wide) {
		const auto name = wide ? call.wide(call[0]) : from_utf8(call.narrow(call[0]));
		const auto resolved = resolve(call, name);
		if (!resolved)
			return;
		if (!resolved->exists) {
			call.fail(2);
			return;
		}
		call.ret(1);
	};
	registry.add("DecryptFileW", 2, [decrypt](ApiCall &call) { decrypt(call, true); });
	registry.add("DecryptFileA", 2, [decrypt](ApiCall &call) { decrypt(call, false); });
	registry.add("EncryptFileW", 1, [](ApiCall &call) { call.fail(50); });
	registry.add("EncryptFileA", 1, [](ApiCall &call) { call.fail(50); });
	registry.add("SetFilePointerEx", 4, [&, resolve, missing, file_of](ApiCall &call) {
		if (call.alone) {
			seek_beside(objects, call, int64_t(call[1]), call.u32(3), [&call](off_t position) {
				if (call[2]) call.store<int64_t>(call[2], position);
				call.ret(1);
			});
			return;
		}
		const auto file = file_of(call[0]);
		if (!file) {
			call.fail(6);
			return;
		}
		const auto method = call.u32(3);
		if (method > 2) {
			call.fail(87);
			return;
		}
		std::unique_lock lock(file->transfer);
		const off_t position = ::lseek(file->descriptor, off_t(int64_t(call[1])), method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);
		const int error = errno;
		lock.unlock();
		if (position < 0) {
			call.fail(error == EINVAL ? 131 : error_of(error));
			return;
		}
		if (call[2]) call.store<int64_t>(call[2], position);
		call.ret(1);
	});
	// The older form splits the distance in two words; the answer is the low word of the position, and 0xffffffff with a last error on
	// failure. A position whose low word is 0xffffffff reads the same, so that success clears the last error; any other leaves it alone.
	registry.add("SetFilePointer", 4, [&, resolve, missing, file_of](ApiCall &call) {
		if (call.alone) {
			const int64_t distance = call[2] ? int64_t(uint64_t(uint32_t(call.load<int32_t>(call[2]))) << 32 | call.u32(1)) : int64_t(call.i32(1));
			seek_beside(objects, call, distance, call.u32(3), [&call](off_t position) {
				if (call[2]) call.store<int32_t>(call[2], int32_t(uint64_t(position) >> 32));
				if (uint32_t(position) == 0xffffffffU)
					call.set_last_error(0);
				call.ret(uint32_t(position));
			});
			return;
		}
		const auto file = file_of(call[0]);
		if (!file) {
			call.fail(6, 0xffffffffU);
			return;
		}
		const auto method = call.u32(3);
		if (method > 2) {
			call.fail(87, 0xffffffffU);
			return;
		}
		const int64_t distance = call[2] ? int64_t(uint64_t(uint32_t(call.load<int32_t>(call[2]))) << 32 | call.u32(1)) : int64_t(call.i32(1));
		std::unique_lock lock(file->transfer);
		const off_t position = ::lseek(file->descriptor, off_t(distance), method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);
		const int error = errno;
		lock.unlock();
		if (position < 0) {
			call.fail(error == EINVAL ? 131 : error_of(error), 0xffffffffU);
			return;
		}
		if (call[2]) call.store<int32_t>(call[2], int32_t(uint64_t(position) >> 32));
		if (uint32_t(position) == 0xffffffffU)
			call.set_last_error(0);
		call.ret(uint32_t(position));
	});
	// Byte-range locks map to open-file-description locks, so they conflict between handles the way Windows locks do.
	const auto lock_range = [file_of](ApiCall &call, int kind, uint64_t offset, uint64_t length, bool wait) {
		const auto file = file_of(call[0]);
		if (!file) {
			call.fail(6);
			return;
		}
		// Windows locks a range exclusively through a handle opened only for reading; the host takes a write lock only on a writable
		// description, so such a handle locks through one of its own, and where none can be opened an exclusive lock becomes a shared one.
		int target = file->descriptor;
		if (const int mode = ::fcntl(target, F_GETFL); mode >= 0 && (mode & O_ACCMODE) == O_RDONLY) {
			if (file->lock_descriptor < 0)
				file->lock_descriptor = ::open(("/proc/self/fd/" + std::to_string(file->descriptor)).c_str(), O_RDWR | O_CLOEXEC);
			if (file->lock_descriptor >= 0)
				target = file->lock_descriptor;
			else if (kind == F_WRLCK)
				kind = F_RDLCK;
		}
		struct flock request{};
		request.l_type = kind;
		request.l_whence = SEEK_SET;
		request.l_start = off_t(offset);
		// A range that reaches past what the host can count (programs lock "everything" with all bits set) runs to the end of the file
		// and beyond, which is what a zero length asks of the host.
		request.l_len = offset > uint64_t(INT64_MAX) || length > uint64_t(INT64_MAX) - offset ? 0 : off_t(length);
		if (offset > uint64_t(INT64_MAX)) {
			call.fail(87);
			return;
		}
		// The last bytes the host can count are where open files leave their marks for one another.
		if (offset >= uint64_t(file_marks)) {
			call.ret(1);
			return;
		}
		if (!request.l_len || length > uint64_t(file_marks) - offset)
			request.l_len = off_t(uint64_t(file_marks) - offset);
		// An empty range locks nothing and conflicts with nothing.
		if (!length) {
			call.ret(1);
			return;
		}
		if (::fcntl(target, wait ? F_OFD_SETLKW : F_OFD_SETLK, &request) < 0) {
			call.fail(errno == EAGAIN || errno == EACCES ? 33 : errno == EINTR ? 995 : error_of(errno));
			return;
		}
		call.ret(1);
	};
	registry.add("LockFileEx", 6, [lock_range](ApiCall &call) {
		const uint64_t offset = call[5] ? call.load<uint64_t>(call[5] + 2 * call.pointer_width()) : 0;
		lock_range(call, (call.u32(1) & 2) ? F_WRLCK : F_RDLCK, offset, call.u32(3) | (uint64_t(call.u32(4)) << 32), !(call.u32(1) & 1));
	});
	registry.add("UnlockFileEx", 5, [lock_range](ApiCall &call) {
		const uint64_t offset = call[4] ? call.load<uint64_t>(call[4] + 2 * call.pointer_width()) : 0;
		lock_range(call, F_UNLCK, offset, call.u32(2) | (uint64_t(call.u32(3)) << 32), false);
	});
	registry.add("LockFile", 5, [lock_range](ApiCall &call) {
		lock_range(call, F_WRLCK, call.u32(1) | (uint64_t(call.u32(2)) << 32), call.u32(3) | (uint64_t(call.u32(4)) << 32), false);
	});
	registry.add("UnlockFile", 5, [lock_range](ApiCall &call) {
		lock_range(call, F_UNLCK, call.u32(1) | (uint64_t(call.u32(2)) << 32), call.u32(3) | (uint64_t(call.u32(4)) << 32), false);
	});
	registry.add("GetFileSizeEx", 2, [&, resolve, missing, file_of](ApiCall &call) {
		if (call.alone) {
			call.store<int64_t>(call[1], size_beside(objects, call));
			call.ret(1);
			return;
		}
		const auto file = file_of(call[0]);
		struct stat metadata{};
		if (!file || ::fstat(file->descriptor, &metadata)) {
			call.fail(6);
			return;
		}
		call.store<int64_t>(call[1], metadata.st_size);
		call.ret(1);
	});
	// As SetFilePointer, a size whose low word is 0xffffffff clears the last error, which tells it from a failure; any other leaves it alone.
	registry.add("GetFileSize", 2, [&, resolve, missing, file_of](ApiCall &call) {
		if (call.alone) {
			const auto size = uint64_t(size_beside(objects, call));
			if (call[1]) call.store<uint32_t>(call[1], uint32_t(size >> 32));
			if (uint32_t(size) == 0xffffffffU)
				call.set_last_error(0);
			call.ret(uint32_t(size));
			return;
		}
		const auto file = file_of(call[0]);
		struct stat metadata{};
		if (!file || ::fstat(file->descriptor, &metadata)) {
			call.fail(6, 0xffffffffU);
			return;
		}
		if (call[1]) call.store<uint32_t>(call[1], uint32_t(uint64_t(metadata.st_size) >> 32));
		if (uint32_t(metadata.st_size) == 0xffffffffU)
			call.set_last_error(0);
		call.ret(uint32_t(metadata.st_size));
	});
	registry.add("GetFileType", 1, [&, resolve, missing, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		if (!file) {
			call.fail(6);
			return;
		}
		// The device of mailslots is none of the kinds GetFileType names.
		if (objects.object_as<MailslotObject>(call[0]) || objects.object_as<MailslotWriter>(call[0])) {
			call.set_last_error(0);
			call.ret(0);
			return;
		}
		call.ret(objects.object_as<PipeObject>(call[0]) ? 3 : ::isatty(file->descriptor) ? 2 : 1);
	});
	registry.add("SetEndOfFile", 1, [&, resolve, missing, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		if (!file || !file->writable()) {
			call.fail(file ? 5 : 6);
			return;
		}
		const off_t position = ::lseek(file->descriptor, 0, SEEK_CUR);
		if (position < 0 || ::ftruncate(file->descriptor, position)) {
			call.fail(error_of(errno));
			return;
		}
		call.ret(1);
	});
	registry.add("FlushFileBuffers", 1, [&, resolve, missing, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		if (!file || !file->writable()) {
			call.fail(file ? 5 : 6);
			return;
		}
		::fsync(file->descriptor);
		call.ret(1);
	});
	// Reparse points are the host's symbolic links. FSCTL_SET_REPARSE_POINT makes an empty directory a mount point (a junction) or
	// a file or directory a symbolic link to the target its REPARSE_DATA_BUFFER names; FSCTL_GET_REPARSE_POINT describes a link,
	// as a mount point when it holds an absolute path to a directory (what a junction is) and as a symbolic link otherwise; and
	// FSCTL_DELETE_REPARSE_POINT removes the link, leaving an empty directory or file. Other control codes are not supported by
	// the host file system, as from a volume whose driver lacks them, and nothing comes back.
	constexpr uint32_t fsctl_set_reparse_point = 0x900a4, fsctl_get_reparse_point = 0x900a8, fsctl_delete_reparse_point = 0x900ac;
	constexpr uint32_t tag_mount_point = 0xa0000003U, tag_symbolic_link = 0xa000000cU;
	registry.add("DeviceIoControl", 8, [&, file_of, relative_target](ApiCall &call) {
		const uint32_t code = call.u32(1);
		if (call[6])
			call.store<uint32_t>(call[6], 0);
		const auto file = file_of(call[0]);
		if (file && file->hid) {
			control_hid_device(context, call, file);
			return;
		}
		if (code != fsctl_set_reparse_point && code != fsctl_get_reparse_point && code != fsctl_delete_reparse_point) {
			call.fail(1);
			return;
		}
		if (!file) {
			call.fail(6);
			return;
		}
		struct stat own{};
		if (::lstat(file->path.c_str(), &own)) {
			call.fail(error_of(errno));
			return;
		}
		const bool link = S_ISLNK(own.st_mode);
		if (code == fsctl_get_reparse_point) {
			if (!link) {
				call.fail(4390);
				return;
			}
			std::error_code error;
			const auto target = std::filesystem::read_symlink(file->path, error);
			if (error) {
				call.fail(error_of(error.value()));
				return;
			}
			const bool absolute = target.is_absolute();
			const bool mount_point = absolute && std::filesystem::is_directory(file->path, error);
			const auto print = absolute ? paths.dos(target) : [&] {
				auto text = from_utf8(target.string());
				for (auto &character : text)
					if (character == u'/')
						character = u'\\';
				return text;
			}();
			const auto substitute = absolute ? u"\\??\\" + print : print;
			// The header, the offsets and lengths of the two names, the flags of a symbolic link, then the names one after the other.
			const size_t names_at = mount_point ? 16 : 20;
			std::vector<uint8_t> bytes(names_at + (substitute.size() + print.size() + 2) * 2, 0);
			put32(bytes, 0, mount_point ? tag_mount_point : tag_symbolic_link);
			const auto put16 = [&](size_t at, size_t value) { const uint16_t word = uint16_t(value); std::memcpy(bytes.data() + at, &word, 2); };
			put16(4, bytes.size() - 8);
			put16(8, 0);
			put16(10, substitute.size() * 2);
			put16(12, (substitute.size() + 1) * 2);
			put16(14, print.size() * 2);
			if (!mount_point)
				put32(bytes, 16, absolute ? 0 : 1);
			std::memcpy(bytes.data() + names_at, substitute.data(), substitute.size() * 2);
			std::memcpy(bytes.data() + names_at + (substitute.size() + 1) * 2, print.data(), print.size() * 2);
			if (call.u32(5) < bytes.size()) {
				if (call.u32(5) >= 8 && call[4])
					call.write(call[4], std::span<const uint8_t>(bytes.data(), 8));
				call.fail(call.u32(5) >= 8 ? 234 : 122);
				return;
			}
			call.write(call[4], bytes);
			if (call[6])
				call.store<uint32_t>(call[6], uint32_t(bytes.size()));
			call.ret(1);
			return;
		}
		if (code == fsctl_delete_reparse_point) {
			if (!link) {
				call.fail(4390);
				return;
			}
			std::error_code error;
			const bool directory = std::filesystem::is_directory(file->path, error);
			if (::unlink(file->path.c_str()) || (directory ? ::mkdir(file->path.c_str(), 0777) : ::close(::open(file->path.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0666)))) {
				call.fail(error_of(errno));
				return;
			}
			call.ret(1);
			return;
		}
		// FSCTL_SET_REPARSE_POINT: the tag, the data length, then the names' offsets and lengths (and a symbolic link's flags).
		if (!call[2] || call.u32(3) < 16) {
			call.fail(4392);
			return;
		}
		const auto header = call.read(call[2], 20);
		uint32_t tag;
		std::memcpy(&tag, header.data(), 4);
		if (tag != tag_mount_point && tag != tag_symbolic_link) {
			call.fail(4394);
			return;
		}
		const auto word = [&](size_t at) { uint16_t value; std::memcpy(&value, header.data() + at, 2); return size_t(value); };
		const size_t names_at = tag == tag_mount_point ? 16 : 20;
		uint32_t flags = 0;
		if (tag == tag_symbolic_link)
			std::memcpy(&flags, header.data() + 16, 4);
		if (word(10) == 0 || names_at + word(8) + word(10) > call.u32(3)) {
			call.fail(4392);
			return;
		}
		const auto bytes = call.read(call[2] + names_at + word(8), word(10));
		std::u16string substitute(bytes.size() / 2, u'\0');
		std::memcpy(substitute.data(), bytes.data(), substitute.size() * 2);
		const bool relative = tag == tag_symbolic_link && (flags & 1);
		if (!relative && substitute.starts_with(u"\\??\\"))
			substitute = substitute.substr(4);
		const auto absolute = relative ? std::nullopt : paths.resolve(substitute);
		if (!relative && !absolute) {
			call.fail(123);
			return;
		}
		if (link) {
			call.fail(4391);
			return;
		}
		const HeldFolder parent(file->path.parent_path());
		const auto name = file->path.filename();
		struct stat named{};
		if (parent.descriptor < 0 || ::fstatat(parent.descriptor, name.c_str(), &named, AT_SYMLINK_NOFOLLOW)) {
			call.fail(error_of(errno));
			return;
		}
		// A link leads only into the prefix's drives: one out of them would outlast the grant that let the program see the place, or reach
		// the prefix's own files. A relative one is resolved from the folder it really is in, which a link on the way to its name can make
		// another folder.
		const auto folder = relative ? paths.real_folder(parent.proc()) : std::optional(std::filesystem::path());
		const auto target = !folder ? std::nullopt : relative ? relative_target(*folder, substitute) : std::optional(absolute->host);
		if (!target || !paths.changeable(file->path) || !paths.in_drives(*target)) {
			sandbox().refuse(target ? *target : file->path, "link");
			call.fail(5);
			return;
		}
		const auto content = relative ? target->lexically_relative(*folder) : *target;
		// A mount point goes on an empty directory, a symbolic link on any file or directory that is empty.
		std::error_code error;
		const bool directory = S_ISDIR(named.st_mode);
		if (tag == tag_mount_point && !directory) {
			call.fail(267);
			return;
		}
		if (directory ? !std::filesystem::is_empty(parent.proc() / name, error) : named.st_size != 0) {
			call.fail(145);
			return;
		}
		if (::unlinkat(parent.descriptor, name.c_str(), directory ? AT_REMOVEDIR : 0) || ::symlinkat(content.c_str(), parent.descriptor, name.c_str())) {
			call.fail(error_of(errno));
			return;
		}
		call.ret(1);
	});
	registry.add("GetFileTime", 4, [&, resolve, missing, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		struct stat metadata{};
		if (!file || ::fstat(file->descriptor, &metadata)) {
			call.fail(6);
			return;
		}
		if (call[1]) call.store<uint64_t>(call[1], filetime(metadata.st_ctim));
		if (call[2]) call.store<uint64_t>(call[2], filetime(metadata.st_atim));
		if (call[3]) call.store<uint64_t>(call[3], filetime(metadata.st_mtim));
		call.ret(1);
	});
	// Setting the times takes FILE_WRITE_ATTRIBUTES, which write access includes; a directory opened for it may be given its times too.
	registry.add("SetFileTime", 4, [&, resolve, missing, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		constexpr uint32_t write_attributes = 0x100, generic_write = 0x40000000, generic_all = 0x10000000, maximum_allowed = 0x02000000;
		if (!file || !(file->writable() || (objects.access_of(call[0]) & (write_attributes | generic_write | generic_all | maximum_allowed)))) {
			call.fail(file ? 5 : 6);
			return;
		}
		timespec times[2]{{0, UTIME_OMIT}, {0, UTIME_OMIT}};
		if (call[2]) if (const auto value = call.load<uint64_t>(call[2])) times[0] = timespec_from(value);
		if (call[3]) if (const auto value = call.load<uint64_t>(call[3])) times[1] = timespec_from(value);
		if (::futimens(file->descriptor, times)) {
			call.fail(error_of(errno));
			return;
		}
		call.ret(1);
	});
	registry.add("GetFileInformationByHandle", 2, [&, resolve, missing, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		struct stat metadata{};
		if (!file || ::fstat(file->descriptor, &metadata)) {
			call.fail(6);
			return;
		}
		std::vector<uint8_t> bytes(52);
		put32(bytes, 0, handle_attributes(*file, metadata));
		put64(bytes, 4, filetime(metadata.st_ctim));
		put64(bytes, 12, filetime(metadata.st_atim));
		put64(bytes, 20, filetime(metadata.st_mtim));
		put32(bytes, 28, uint32_t(metadata.st_dev));
		put32(bytes, 32, uint32_t(uint64_t(metadata.st_size) >> 32));
		put32(bytes, 36, uint32_t(metadata.st_size));
		put32(bytes, 40, uint32_t(metadata.st_nlink));
		put32(bytes, 44, uint32_t(uint64_t(metadata.st_ino) >> 32));
		put32(bytes, 48, uint32_t(metadata.st_ino));
		call.write(call[1], bytes);
		call.ret(1);
	});
	// The host file systems keep no 8.3 names: a valid request on an open file is accepted and leaves nothing to record, as a volume with
	// short name generation turned off does.
	registry.add("SetFileShortNameW", 2, [file_of](ApiCall &call) {
		if (!file_of(call[0])) {
			call.fail(6);
			return;
		}
		if (!call[1] || call.wide(call[1], 13).size() > 12) {
			call.fail(87);
			return;
		}
		call.ret(1);
	});
	// The information classes programs set on an open file: times, renaming, deletion on close, the file's length and I/O hints.
	registry.add("SetFileInformationByHandle", 4, [&, resolve, resolve_change, missing, file_of](ApiCall &call) {
		const auto file = file_of(call[0]);
		if (!file || !call[2]) {
			call.fail(file ? 87 : 6);
			return;
		}
		const uint32_t size = call.u32(3);
		const size_t width = call.pointer_width();
		switch (call.u32(1)) {
		case 0: {
			if (size < 36) {
				call.fail(24);
				return;
			}
			// Zero leaves a time as it is; the change time is the host's to keep.
			const auto bytes = call.read(call[2], 36);
			const auto time_at = [&](size_t at) { int64_t value; std::memcpy(&value, bytes.data() + at, 8); return value; };
			// Attributes that are zero stay too. A file the program may change takes the read-only flag as SetFileAttributesW gives it,
			// through a handle that may write attributes; a folder keeps its permissions.
			uint32_t attributes;
			std::memcpy(&attributes, bytes.data() + 32, 4);
			const bool flagged = attributes != 0;
			if (flagged && (!paths.changeable(file->path) || !(file->access & (0x100U | 0x40000000U | 0x10000000U)))) {
				call.fail(5);
				return;
			}
			timespec times[2] = {{0, UTIME_OMIT}, {0, UTIME_OMIT}};
			const auto convert = [](int64_t value, timespec &out) {
				if (value <= 0)
					return;
				const uint64_t unix = uint64_t(value) - filetime_epoch_offset;
				out = {time_t(unix / 10000000ULL), long(unix % 10000000ULL) * 100};
			};
			convert(time_at(8), times[0]);
			convert(time_at(16), times[1]);
			if ((times[0].tv_nsec != UTIME_OMIT || times[1].tv_nsec != UTIME_OMIT) && ::futimens(file->descriptor, times)) {
				call.fail(error_of(errno));
				return;
			}
			struct stat metadata{};
			if (flagged)
				keep_file_attributes(file->path, file->directory, attributes);
			if (flagged && !file->directory && (::fstat(file->descriptor, &metadata) ||
					::fchmod(file->descriptor, attributes & attribute_readonly ? metadata.st_mode & 07555 : (metadata.st_mode & 07777) | 0200))) {
				call.fail(error_of(errno));
				return;
			}
			call.ret(1);
			return;
		}
		case 3: case 22: {
			// FILE_RENAME_INFO: the replace flag (a byte, or flags for the Ex class), a root directory handle and the counted new name.
			const size_t header = width == 4 ? 12 : 20;
			if (size < header) {
				call.fail(24);
				return;
			}
			const uint32_t flags = call.u32(1) == 22 ? call.load<uint32_t>(call[2]) : call.load<uint8_t>(call[2]) ? 1U : 0U;
			const uint32_t length = call.load<uint32_t>(call[2] + (width == 4 ? 8 : 16));
			if (call.load_pointer(call[2] + width) || length % 2 || header + length > size) {
				call.fail(87);
				return;
			}
			const auto bytes = call.read(call[2] + header, length);
			std::u16string name(length / 2, u'\0');
			std::memcpy(name.data(), bytes.data(), length);
			auto target = paths.changeable(file->path) ? resolve_change(call, name) : std::nullopt;
			if (!target) {
				if (!paths.changeable(file->path))
					call.fail(5);
				return;
			}
			if (target->exists && !(flags & 1)) {
				call.fail(183);
				return;
			}
			if (!rename_keeps_links_in_drives(paths, file->path, target->host)) {
				sandbox().refuse(target->host, "link");
				call.fail(5);
				return;
			}
			if (!paths.prepare_change(*target, false)) {
				call.fail(5);
				return;
			}
			if (host_rename(file->path, target->host)) {
				call.fail(error_of(errno, !target->parent_exists));
				return;
			}
			app_layer().hide(file->path);
			file->path = target->host;
			file->dos_path = paths.dos(target->host);
			call.ret(1);
			return;
		}
		case 4: case 21: {
			// Deletion when the last handle closes; POSIX semantics take the name away at once.
			if (size < (call.u32(1) == 21 ? 4U : 1U)) {
				call.fail(24);
				return;
			}
			const uint32_t flags = call.u32(1) == 21 ? call.load<uint32_t>(call[2]) : call.load<uint8_t>(call[2]) ? 1U : 0U;
			if ((flags & 1) && !paths.changeable(file->path)) {
				call.fail(5);
				return;
			}
			if ((flags & 1) && file->directory && !file->link && !std::filesystem::is_empty(file->path)) {
				call.fail(145);
				return;
			}
			if ((flags & 3) == 3) {
				if (host_remove(file->path, file->directory && !file->link) && errno != ENOENT) {
					call.fail(error_of(errno));
					return;
				}
				app_layer().hide(file->path);
				file->flags &= ~0x04000000U;
			} else if (flags & 1) {
				file->flags |= 0x04000000U;
			} else {
				file->flags &= ~0x04000000U;
			}
			call.ret(1);
			return;
		}
		case 5: case 6: {
			if (size < 8) {
				call.fail(24);
				return;
			}
			const auto requested = call.load<int64_t>(call[2]);
			struct stat metadata{};
			if (requested < 0 || !file->writable() || ::fstat(file->descriptor, &metadata)) {
				call.fail(requested < 0 ? 87 : 5);
				return;
			}
			// An allocation size only shortens a file that is longer; the end of file sets the length either way.
			if ((call.u32(1) == 6 || requested < metadata.st_size) && ::ftruncate(file->descriptor, off_t(requested))) {
				call.fail(error_of(errno));
				return;
			}
			call.ret(1);
			return;
		}
		case 12:
			call.ret(1);
			return;
		default:
			call.fail(87);
			return;
		}
	});
	// The volume keeps no code integrity signing levels with its files, as one without extended attributes: a program that caches a level
	// it checked is told the file system cannot, and checks the signature again next time.
	const auto signing_level = [file_of](ApiCall &call) {
		call.fail(file_of(call[0]) ? 50 : 6);
	};
	registry.add("GetCachedSigningLevel", 6, signing_level);
	registry.add("SetCachedSigningLevel", 4, [file_of](ApiCall &call) {
		call.fail(file_of(call[3]) ? 50 : 6);
	});
	// What a file is, asked by its name alone, is not offered, as on a file system without that path: the caller opens the file.
	registry.add("GetFileInformationByName", 4, [](ApiCall &call) { call.fail(50); });
	registry.add("GetFileInformationByHandleEx", 4, [&, resolve, missing, file_of, query_directory](ApiCall &call) {
		// The directory classes read a directory's entries as NtQueryDirectoryFile does, in the record of the matching native class:
		// FileIdBothDirectoryInfo (10), FileFullDirectoryInfo (14) and FileIdExtdDirectoryInfo (19), and their restarting forms.
		if (const uint32_t kind = call.u32(1); kind == 10 || kind == 11 || kind == 14 || kind == 15 || kind == 19 || kind == 20) {
			const uint32_t native = kind <= 11 ? 37 : kind <= 15 ? 2 : 60;
			const uint64_t status_block = call.process.map_memory(4096, PROT_READ | PROT_WRITE);
			struct Unmap {
				NativeProcess &process;
				uint64_t address;
				~Unmap() { try { process.unmap_memory(address); } catch (...) {} }
			} unmap{call.process, status_block};
			ApiCall inner(call.process, call.environment, {call[0], 0, 0, 0, status_block, call[2], call.u32(3), native, 0, 0,
				uint64_t(kind == 11 || kind == 15 || kind == 20)});
			query_directory(inner);
			const uint32_t status = uint32_t(inner.result);
			if (status == 0) {
				call.ret(1);
				return;
			}
			call.fail(error_of_status(status));
			return;
		}
		const auto file = file_of(call[0]);
		struct stat metadata{};
		if (!file || ::fstat(file->descriptor, &metadata)) {
			call.fail(6);
			return;
		}
		std::vector<uint8_t> bytes;
		switch (call.u32(1)) {
		case 0:
			bytes.assign(40, 0);
			put64(bytes, 0, filetime(metadata.st_ctim));
			put64(bytes, 8, filetime(metadata.st_atim));
			put64(bytes, 16, filetime(metadata.st_mtim));
			put64(bytes, 24, filetime(metadata.st_ctim));
			put32(bytes, 32, handle_attributes(*file, metadata));
			break;
		case 1:
			bytes.assign(24, 0);
			put64(bytes, 0, uint64_t(metadata.st_blocks) * 512);
			put64(bytes, 8, uint64_t(metadata.st_size));
			put32(bytes, 16, uint32_t(metadata.st_nlink));
			bytes[20] = (file->flags & 0x04000000U) ? 1 : 0;
			bytes[21] = S_ISDIR(metadata.st_mode) ? 1 : 0;
			break;
		case 2: {
			// The name without its drive, as the volume knows it.
			const auto name = file->dos_path.size() >= 2 && file->dos_path[1] == u':' ? file->dos_path.substr(2) : file->dos_path;
			bytes.assign(4 + name.size() * 2, 0);
			put32(bytes, 0, uint32_t(name.size() * 2));
			std::memcpy(bytes.data() + 4, name.data(), name.size() * 2);
			if (bytes.size() > call.u32(3)) {
				if (call.u32(3) >= 4)
					call.write(call[2], std::span<const uint8_t>(bytes.data(), call.u32(3)));
				call.fail(234);
				return;
			}
			break;
		}
		case 9:
			bytes.assign(8, 0);
			put32(bytes, 0, handle_attributes(*file, metadata));
			if (file->link)
				put32(bytes, 4, 0xa000000cU);
			break;
		case 18:
			bytes.assign(24, 0);
			put64(bytes, 0, uint64_t(metadata.st_dev));
			put64(bytes, 8, uint64_t(metadata.st_ino));
			break;
		default:
			call.fail(87);
			return;
		}
		if (bytes.size() > call.u32(3)) {
			call.fail(24);
			return;
		}
		call.write(call[2], bytes);
		call.ret(1);
	});
	// GetFinalPathNameByHandle names the file a handle has open by where it is, not by how it was opened: the drive path normalized from
	// the host file, a folder without its closing backslash unless it is the drive's root, as programs that compare it with paths they
	// build expect. The flags choose the volume's form: \\?\C:\ (VOLUME_NAME_DOS, 0), the volume's \\?\Volume{GUID}\ name (1), its
	// \Device\HarddiskVolumeN (2) or none (4); FILE_NAME_OPENED (8) names the same file here. The count leaves the terminator out, or
	// includes it when the buffer is too small.
	const auto final_path = [&paths, &context, file_of](ApiCall &call, bool wide) {
		const auto file = file_of(call[0]);
		if (!file) {
			call.fail(6);
			return;
		}
		const uint32_t flags = call.u32(3), volume = flags & 7;
		if ((flags & ~0xfU) || volume == 3 || volume > 4) {
			call.fail(87);
			return;
		}
		const auto dos = file->path.empty() ? file->dos_path : paths.dos(file->path);
		if (dos.size() < 3 || dos[1] != u':' || dos[2] != u'\\') {
			call.fail(3);
			return;
		}
		std::u16string text;
		if (volume == 0)
			text = u"\\\\?\\" + dos;
		else if (volume == 1)
			text = NativePaths::volume_name(dos[0]) + dos.substr(3);
		else if (volume == 2)
			text = NativePaths::device_path(dos);
		else
			text = dos.substr(2);
		if (text.empty()) {
			call.fail(3);
			return;
		}
		const auto narrow = wide ? std::string() : to_ansi(text, system_ansi_page());
		const size_t length = wide ? text.size() : narrow.size(), capacity = call.u32(2);
		if (!call[1] || capacity <= length) {
			call.ret(length + 1);
			return;
		}
		if (wide)
			call.put_wide(call[1], text, capacity);
		else
			call.put_narrow(call[1], narrow, capacity);
		call.ret(length);
	};
	registry.add("GetFinalPathNameByHandleW", 4, [final_path](ApiCall &call) { final_path(call, true); });
	registry.add("GetFinalPathNameByHandleA", 4, [final_path](ApiCall &call) { final_path(call, false); });
	registry.add("GetFileAttributesW", 1, [&, resolve, missing, file_of](ApiCall &call) {
		call.ret(UINT32_MAX);
		const auto name = call.wide(call[0]);
		// Beside the turn (see beside_api) only a path found without what the turn changes.
		if (call.alone && !paths.resolves_alone(name))
			throw ApiNeedsTurn{};
		const auto resolved = resolve(call, name);
		struct stat metadata{};
		if (!resolved)
			return;
		if (NativePaths::device(name)) {
			call.ret(attribute_archive);
			return;
		}
		struct stat own{};
		const auto [folder, place] = paths.place(resolved->host);
		if (!resolved->exists || ::fstatat(folder, place, &own, AT_SYMLINK_NOFOLLOW)) {
			call.set_last_error(missing(*resolved));
			return;
		}
		const bool link = S_ISLNK(own.st_mode);
		if (!link || ::fstatat(folder, place, &metadata, 0))
			metadata = own;
		call.set_last_error(0);
		const std::string_view whole = resolved->host.native();
		call.ret(attributes_of(metadata, whole.substr(whole.rfind('/') + 1), kept_file_attributes(folder, place)) | (link ? attribute_reparse : 0));
	});
	registry.add("GetFileAttributesExW", 3, [&, resolve, missing, file_of](ApiCall &call) {
		const auto name = call.wide(call[0]);
		if (call.u32(1) != 0) {
			call.fail(87);
			return;
		}
		const auto resolved = resolve(call, name);
		if (!resolved)
			return;
		if (!resolved->exists) {
			call.set_last_error(missing(*resolved));
			return;
		}
		call.write(call[2], attribute_data(entry_of(resolved->host, u"")));
		call.ret(1);
	});
	registry.add("SetFileAttributesW", 2, [&, resolve, resolve_change, missing, file_of](ApiCall &call) {
		auto resolved = resolve_change(call, call.wide(call[0]));
		if (!resolved)
			return;
		struct stat metadata{};
		if (!resolved->exists || !paths.prepare_change(*resolved) || ::stat(resolved->host.c_str(), &metadata)) {
			call.set_last_error(missing(*resolved));
			return;
		}
		// The read-only flag of a folder does not stop files being made inside it: the shell sets it on the folders it customizes, so a
		// folder keeps its permissions.
		keep_file_attributes(resolved->host, S_ISDIR(metadata.st_mode), call.u32(1));
		if (S_ISDIR(metadata.st_mode)) {
			call.ret(1);
			return;
		}
		mode_t mode = metadata.st_mode & 07777;
		mode = call.u32(1) & attribute_readonly ? mode & ~0222 : mode | 0200;
		if (::chmod(resolved->host.c_str(), mode)) {
			call.fail(error_of(errno));
			return;
		}
		call.ret(1);
	});
	registry.add("CreateDirectoryW", 2, [&, resolve, resolve_change, missing, file_of, path_at](ApiCall &call) {
		const auto name = path_at(call, 0);
		// A folder that is there already is ERROR_ALREADY_EXISTS whether or not the program may change it, as on Windows: a program
		// that makes each folder of a path in turn goes on past the ones it may only read, and nothing was refused.
		if (const auto seen = resolve(call, name); !seen || seen->exists) {
			if (seen)
				call.set_last_error(183);
			return;
		}
		auto resolved = resolve_change(call, name);
		if (!resolved)
			return;
		if (resolved->parent_exists && !paths.prepare_change(*resolved, false)) {
			call.fail(5);
			return;
		}
		if (host_mkdir(resolved->host)) {
			call.fail(error_of(errno, !resolved->parent_exists));
			return;
		}
		keep_created_security(call, paths, name, call[1]);
		call.ret(1);
	});
	registry.add("RemoveDirectoryW", 1, [&, resolve, resolve_change, missing, file_of, path_at](ApiCall &call) {
		const auto resolved = resolve_change(call, path_at(call, 0));
		if (!resolved)
			return;
		if (const int failure = resolved->exists ? paths.remove(resolved->host, true) : ENOENT) {
			call.fail(error_of(failure, !resolved->parent_exists));
			return;
		}
		call.ret(1);
	});
	registry.add("DeleteFileW", 1, [&, resolve, resolve_change, missing, file_of, path_at](ApiCall &call) {
		const auto resolved = resolve_change(call, path_at(call, 0));
		if (!resolved)
			return;
		if (resolved->exists && file_refuses(resolved->host, {.remove = true})) {
			call.fail(32);
			return;
		}
		if (const int failure = resolved->exists ? paths.remove(resolved->host, false) : ENOENT) {
			call.fail(failure == EISDIR ? 5 : error_of(failure, !resolved->parent_exists));
			return;
		}
		call.ret(1);
	});
	// A symbolic link becomes a host one. A relative target stays relative to the link's directory, so the tree it lives in can move;
	// the target is spelled as the host names it, since the host lookup through the link does not ignore case.
	registry.add("CreateSymbolicLinkW", 3, [&, resolve, resolve_change, relative_target](ApiCall &call) {
		const auto link_name = paths.full(call.wide(call[0]));
		const auto target_name = call.wide(call[1]);
		auto link = link_name.empty() ? std::nullopt : resolve_change(call, link_name);
		if (!link)
			return;
		if (target_name.empty()) {
			call.fail(87);
			return;
		}
		const bool relative = !(target_name.size() > 1 && target_name[1] == u':') && target_name[0] != u'\\';
		const auto absolute = relative ? std::nullopt : resolve(call, target_name);
		if (!relative && !absolute)
			return;
		if (link->exists) {
			call.set_last_error(183);
			return;
		}
		if (absolute && !paths.in_drives(absolute->host)) {
			sandbox().refuse(absolute->host, "link");
			call.fail(5);
			return;
		}
		// The link goes where the program's changes go, its layer included, and points from there.
		if (link->parent_exists && !paths.prepare_change(*link, false)) {
			call.fail(5);
			return;
		}
		// A relative link is resolved from the folder it really is in, which a link on the way to its name can make another folder.
		const HeldFolder parent(link->host.parent_path());
		if (parent.descriptor < 0) {
			call.fail(error_of(errno, !link->parent_exists));
			return;
		}
		const auto folder = relative ? paths.real_folder(parent.proc()) : std::optional(std::filesystem::path());
		const auto target = !folder ? std::nullopt : relative ? relative_target(*folder, target_name) : std::optional(absolute->host);
		if (!target) {
			sandbox().refuse(link->host, "link");
			call.fail(5);
			return;
		}
		const auto content = relative ? target->lexically_relative(*folder) : *target;
		if (::symlinkat(content.c_str(), parent.descriptor, link->host.filename().c_str())) {
			call.fail(error_of(errno, !link->parent_exists));
			return;
		}
		call.ret(1);
	});
	registry.add("CreateHardLinkW", 3, [&, resolve, resolve_change, missing](ApiCall &call) {
		auto link = resolve_change(call, call.wide(call[0]));
		auto existing = link ? resolve(call, call.wide(call[1])) : std::nullopt;
		if (!link || !existing)
			return;
		// A file of the prefix is linked only within its drives: its other folders are the runtime's own.
		if ((paths.in_prefix(existing->host) && !paths.in_drives(existing->host)) || (paths.in_prefix(link->host) && !paths.in_drives(link->host))) {
			sandbox().refuse(existing->host, "link");
			call.fail(5);
			return;
		}
		// A hard link joins only two places the program may write: through the new name it could change a file it may only read.
		// shortcut: a link from a grant for this run, which the programs it starts get too, into a lasting grant outlasts them; the
		// confinement allows such a link to the program's own host calls too. Upgrade if grants must be withdrawn from files.
		if (!existing->writable) {
			sandbox().refuse(existing->host, "link");
			call.fail(5);
			return;
		}
		// A host file gets no name in the prefix, which would outlast the grant that let the program reach it: the two are different
		// drives, which no hard link joins.
		if (paths.in_prefix(link->host) && !paths.in_prefix(existing->host)) {
			call.fail(17);
			return;
		}
		if (!existing->exists) {
			call.set_last_error(missing(*existing));
			return;
		}
		if (link->exists) {
			call.set_last_error(183);
			return;
		}
		// Nor does a name in a folder that a "write" line grants every program join a file only this program reaches: one of an
		// "app-write" line, of a grant for this run (and the programs it starts) or of its layer, which a prefix file it does not own is
		// copied to below. shortcut: as above, only this call keeps the rule; the confinement allows such a link to the program's own
		// host calls. Upgrade with the one above.
		if (sandbox().shared(link->host) && !paths.shared(existing->host) && !sandbox().shared(existing->host)) {
			sandbox().refuse(link->host, "link");
			call.fail(5);
			return;
		}
		// The usual reasons link() fails are found before the copy below, which they would make for nothing: a missing folder, a folder
		// to link, or a new name on another file system than the source. The new name's folder may not be there yet: a name the program
		// deleted from the prefix comes back in its layer, whose folder prepare_change() makes.
		struct stat source{}, folder{};
		if (!link->parent_exists || ::lstat(existing->host.c_str(), &source)) {
			call.fail(link->parent_exists ? error_of(errno) : 3);
			return;
		}
		if (S_ISDIR(source.st_mode) || (!::stat(link->host.parent_path().c_str(), &folder) && source.st_dev != folder.st_dev)) {
			call.fail(S_ISDIR(source.st_mode) ? 5 : 17);
			return;
		}
		// A prefix file the program does not own is copied to its layer first, as for a write, and the new name joins the copy. A failed
		// link removes that copy, so the source name still follows the shared file; resolve() gives a layer copy made before, so a host
		// that changes here is a fresh copy.
		const auto shared_host = existing->host;
		const bool prepared = paths.prepare_change(*existing) && paths.prepare_change(*link, false);
		// The source is held as it is, a symbolic link not followed, and linked through its descriptor, as linkat(2) documents for one
		// (AT_EMPTY_PATH needs a capability): what is checked is what gets linked. A hard link to a relative symbolic link is that link in
		// another folder, so from there it must still lead into the prefix's drives.
		const HeldFolder parent(prepared ? link->host.parent_path() : std::filesystem::path());
		const int pinned = prepared ? ::open(existing->host.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC) : -1;
		struct stat held{};
		uint32_t error = !prepared ? 5U : parent.descriptor < 0 || pinned < 0 || ::fstat(pinned, &held) ? error_of(errno) : 0U;
		if (!error && S_ISLNK(held.st_mode)) {
			char text[4096];
			const auto length = ::readlinkat(pinned, "", text, sizeof text);
			const std::filesystem::path content(std::string(text, size_t(std::max<ssize_t>(length, 0))));
			const auto folder = paths.real_folder(parent.proc());
			if (length < 0 || (content.is_relative() && length > 0 && (!folder || !paths.in_drives(*folder / content)))) {
				sandbox().refuse(existing->host, "link");
				error = 5;
			}
		}
		if (!error && ::linkat(AT_FDCWD, ("/proc/self/fd/" + std::to_string(pinned)).c_str(), parent.descriptor, link->host.filename().c_str(),
				AT_SYMLINK_FOLLOW))
			error = error_of(errno);
		if (pinned >= 0)
			::close(pinned);
		if (error) {
			std::error_code ignored;
			if (existing->host != shared_host)
				std::filesystem::remove(existing->host, ignored);
			// A name the program deleted from the prefix stays deleted. shortcut: a new prefix name stays the program's, so it later
			// changes in place what another program makes there, as after prepare_change()'s other callers fail; upgrade with a way to
			// drop a claim.
			app_layer().hide(link->host);
			call.fail(error);
			return;
		}
		call.ret(1);
	});
	const auto copy_file = [&, missing](ApiCall &call, const NativePaths::Resolved &from, const NativePaths::Resolved &to, bool fail_if_exists) {
		if (!from.exists) {
			call.set_last_error(missing(from));
			return;
		}
		if (to.exists && fail_if_exists) {
			call.set_last_error(80);
			return;
		}
		if (file_refuses(from.host, {.read = true}) || (to.exists && file_refuses(to.host, {.write = true}))) {
			call.fail(32);
			return;
		}
		const int source = open_host(from.host, O_RDONLY);
		if (source < 0) {
			call.fail(error_of(errno));
			return;
		}
		struct stat metadata{}, there{};
		::fstat(source, &metadata);
		// A file copied onto itself, under this name or another, is refused before the target is emptied: the source is open without a
		// share for writing.
		if (to.exists && ::stat(to.host.c_str(), &there) == 0 && there.st_dev == metadata.st_dev && there.st_ino == metadata.st_ino) {
			::close(source);
			call.fail(32);
			return;
		}
		const int target = open_host(to.host, O_WRONLY | O_CREAT | O_TRUNC, metadata.st_mode & 0777);
		if (target < 0) {
			const int error = errno;
			::close(source);
			call.fail(error_of(error, !to.parent_exists));
			return;
		}
		std::vector<char> buffer(1 << 16);
		bool good = true;
		for (;;) {
			const ssize_t count = ::read(source, buffer.data(), buffer.size());
			if (count <= 0) {
				good = count == 0;
				break;
			}
			if (::write(target, buffer.data(), size_t(count)) != count) {
				good = false;
				break;
			}
		}
		if (good) {
			const timespec times[]{metadata.st_atim, metadata.st_mtim};
			good = ::futimens(target, times) == 0;
			copy_file_attributes(from.host, to.host);
		}
		const int error = errno;
		::close(source);
		::close(target);
		if (!good) {
			call.fail(error_of(error));
			return;
		}
		call.ret(1);
	};
	registry.add("CopyFileW", 3, [&, resolve, resolve_change, missing, file_of, copy_file](ApiCall &call) {
		const auto from = resolve(call, call.wide(call[0]));
		auto to = from ? resolve_change(call, call.wide(call[1])) : std::nullopt;
		if (from && to && to->parent_exists && !paths.prepare_change(*to, false))
			call.fail(5);
		else if (from && to)
			copy_file(call, *from, *to, call.u32(2));
	});
	registry.add("CopyFileExW", 6, [&, resolve, resolve_change, missing, file_of, copy_file](ApiCall &call) {
		const auto from = resolve(call, call.wide(call[0]));
		auto to = from ? resolve_change(call, call.wide(call[1])) : std::nullopt;
		if (from && to && to->parent_exists && !paths.prepare_change(*to, false))
			call.fail(5);
		else if (from && to)
			copy_file(call, *from, *to, call.u32(5) & 1);
	});
	registry.add("MoveFileExW", 3, [&, resolve, resolve_change, missing, file_of, copy_file](ApiCall &call) {
		const auto flags = call.u32(2);
		// MOVEFILE_DELAY_UNTIL_REBOOT: the move, or the deletion when no target is named, waits for the next start of Windows, which
		// `raven --reboot` stands for.
		if (flags & 4) {
			const auto from_name = paths.full(call.wide(call[0]));
			const auto to_name = call[1] ? paths.full(call.wide(call[1])) : std::u16string();
			if (from_name.empty() || (call[1] && to_name.empty())) {
				call.fail(123);
				return;
			}
			if (!queue_pending_rename(NativePrefix::from_environment(), from_name, to_name, flags & 1)) {
				call.fail(5);
				return;
			}
			call.ret(1);
			return;
		}
		auto from = resolve_change(call, call.wide(call[0]));
		if (!from)
			return;
		if (!call[1]) {
			call.fail(87);
			return;
		}
		auto to = resolve_change(call, call.wide(call[1]));
		if (!to)
			return;
		if (!from->exists) {
			call.set_last_error(missing(*from));
			return;
		}
		if (to->exists && !(flags & 1)) {
			call.set_last_error(183);
			return;
		}
		if (file_refuses(from->host, {.remove = true}) || (to->exists && file_refuses(to->host, {.remove = true}))) {
			call.fail(32);
			return;
		}
		if (!rename_keeps_links_in_drives(paths, from->host, to->host)) {
			sandbox().refuse(to->host, "link");
			call.fail(5);
			return;
		}
		// An installed program moves its own copy of a file it does not own: the prefix's stays, hidden from it.
		if (!paths.prepare_change(*from, true, true) || (to->parent_exists && !paths.prepare_change(*to, false))) {
			call.fail(5);
			return;
		}
		if (host_rename(from->host, to->host)) {
			if (errno == EXDEV && (flags & 2)) {
				copy_file(call, *from, *to, false);
				if (call.result && !host_remove(from->host, false))
					app_layer().hide(from->host);
				return;
			}
			call.fail(error_of(errno, !to->parent_exists));
			return;
		}
		app_layer().hide(from->host);
		call.ret(1);
	});
	registry.add("MoveFileW", 2, [&, resolve, resolve_change, missing, file_of, copy_file, path_at](ApiCall &call) {
		const auto name = path_at(call, 0);
		const auto seen = resolve(call, name);
		if (!seen)
			return;
		// What is not there cannot be moved, whether or not the program may change its folder.
		if (!seen->exists) {
			call.set_last_error(missing(*seen));
			return;
		}
		auto from = resolve_change(call, name);
		auto to = from ? resolve_change(call, path_at(call, 1)) : std::nullopt;
		if (!from || !to)
			return;
		if (to->exists) {
			call.set_last_error(183);
			return;
		}
		if (file_refuses(from->host, {.remove = true}) || (to->exists && file_refuses(to->host, {.remove = true}))) {
			call.fail(32);
			return;
		}
		if (!rename_keeps_links_in_drives(paths, from->host, to->host)) {
			sandbox().refuse(to->host, "link");
			call.fail(5);
			return;
		}
		if (!paths.prepare_change(*from, true, true) || (to->parent_exists && !paths.prepare_change(*to, false))) {
			call.fail(5);
			return;
		}
		if (host_rename(from->host, to->host)) {
			call.fail(error_of(errno, !to->parent_exists));
			return;
		}
		app_layer().hide(from->host);
		call.ret(1);
	});
	registry.add("ReplaceFileW", 6, [&, resolve, resolve_change, missing, file_of, copy_file](ApiCall &call) {
		auto replaced = resolve_change(call, call.wide(call[0]));
		auto replacement = resolve_change(call, call.wide(call[1]));
		if (!replaced || !replacement)
			return;
		if (!replaced->exists) {
			call.set_last_error(1176);
			return;
		}
		if (!replacement->exists) {
			call.set_last_error(1177);
			return;
		}
		if (!rename_keeps_links_in_drives(paths, replacement->host, replaced->host)) {
			sandbox().refuse(replaced->host, "link");
			call.fail(5);
			return;
		}
		if (!paths.prepare_change(*replaced) || !paths.prepare_change(*replacement)) {
			call.fail(5);
			return;
		}
		if (call[2]) {
			auto backup = resolve_change(call, call.wide(call[2]));
			if (!backup)
				return;
			if (backup->parent_exists && !paths.prepare_change(*backup, false)) {
				call.fail(5);
				return;
			}
			copy_file(call, *replaced, *backup, false);
			if (!call.result) {
				call.set_last_error(1175);
				return;
			}
			call.result = 0;
		}
		if (host_rename(replacement->host, replaced->host)) {
			call.fail(1175);
			return;
		}
		app_layer().hide(replacement->host);
		call.ret(1);
	});
	registry.add("GetCurrentDirectoryW", 2, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		const auto &text = paths.current();
		const size_t capacity = call.u32(0);
		const size_t length = text.size() > 3 ? text.size() : 3;
		call.put_wide(call[1], text.size() == 2 ? text + u"\\" : text, capacity);
		call.ret(capacity > length ? length : length + 1);
	});
	registry.add("SetCurrentDirectoryW", 1, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		const auto name = call.wide(call[0]);
		if (!paths.set_current(name)) {
			call.fail(name.empty() ? 123 : 2);
			return;
		}
		call.ret(1);
	});
	registry.add("GetFullPathNameW", 4, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		const auto name = call.wide(call[0]);
		if (name.empty()) {
			call.fail(87);
			return;
		}
		const auto separator = [](char16_t c) { return c == u'\\' || c == u'/'; };
		std::u16string text;
		if (name.starts_with(u"\\\\?\\")) {
			// A path in the Win32 file namespace is passed through as written.
			text = name;
		} else if (name.size() >= 2 && separator(name[0]) && separator(name[1])) {
			// A device path (\\.\pipe\name) keeps \\.\ as its root, a UNC path its server and share; the rest loses its . and ..
			// components, which never climb above the root.
			size_t at = 2;
			const bool device = name.size() >= 4 && (name[2] == u'.' || name[2] == u'?') && separator(name[3]);
			if (device)
				at = 4;
			else
				for (int part = 0; part < 2; ++part) {
					while (at < name.size() && !separator(name[at]))
						++at;
					if (part == 0 && at < name.size())
						++at;
				}
			text = u"\\\\" + name.substr(2, at - 2);
			for (auto &character : text)
				if (character == u'/')
					character = u'\\';
			const size_t root = text.size();
			for (size_t start = at; start < name.size();) {
				size_t end = start;
				while (end < name.size() && !separator(name[end]))
					++end;
				const auto part = name.substr(start, end - start);
				if (part == u"..") {
					const auto slash = text.find_last_of(u'\\');
					if (text.size() > root && slash != text.npos && slash >= root)
						text.resize(slash);
				} else if (!part.empty() && part != u".") {
					if (!text.ends_with(u'\\'))
						text.push_back(u'\\');
					text += part;
				}
				start = end + 1;
			}
			if (separator(name.back()) && !text.ends_with(u'\\'))
				text.push_back(u'\\');
		} else {
			text = paths.full(name);
			// A drive the caller names keeps its letter as written.
			if (!text.empty() && name.size() > 2 && name[1] == u':' && separator(name[2]))
				text[0] = name[0];
		}
		if (text.empty()) {
			call.fail(123);
			return;
		}
		const size_t capacity = call.u32(1);
		if (capacity <= text.size()) {
			call.ret(text.size() + 1);
			return;
		}
		call.put_wide(call[2], text, capacity);
		if (call[3]) {
			const auto slash = text.find_last_of(u'\\');
			call.store_pointer(call[3], slash == text.npos || slash + 1 == text.size() ? 0 : call[2] + (slash + 1) * 2);
		}
		call.ret(text.size());
	});
	// The path as given, each component after its root in the long form the directory holds: the folders keep no 8.3 names, so that is
	// the entry's own name (its case may differ from the caller's). Relative paths stay relative and the separators stay as written.
	registry.add("GetLongPathNameW", 3, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		const auto name = call.wide(call[0]);
		const auto resolved = resolve(call, name);
		if (!resolved)
			return;
		if (!resolved->exists) {
			call.set_last_error(missing(*resolved));
			return;
		}
		const auto separator = [](char16_t c) { return c == u'\\' || c == u'/'; };
		size_t root = 0;
		if (name.starts_with(u"\\\\?\\") || name.starts_with(u"\\\\.\\"))
			root = 4;
		if (name.size() >= root + 2 && name[root + 1] == u':')
			root += 2;
		else if (root == 0 && name.size() >= 2 && separator(name[0]) && separator(name[1])) {
			// \\server\share: both stay as written.
			size_t at = 2;
			for (int parts = 0; parts < 2 && at < name.size(); ++parts) {
				while (at < name.size() && !separator(name[at]))
					++at;
				if (parts == 0 && at < name.size())
					++at;
			}
			root = at;
		}
		std::u16string text = name.substr(0, root);
		for (size_t at = root; at < name.size();) {
			if (separator(name[at])) {
				text.push_back(name[at++]);
				continue;
			}
			size_t end = at;
			while (end < name.size() && !separator(name[end]))
				++end;
			const auto component = name.substr(at, end - at);
			if (component != u"." && component != u"..") {
				const auto here = paths.resolve(name.substr(0, end));
				text += here && here->exists && !here->host.filename().empty() ? from_utf8(here->host.filename().string()) : component;
			} else {
				text += component;
			}
			at = end;
		}
		const size_t capacity = call.u32(2);
		call.put_wide(call[1], text, capacity);
		call.ret(capacity > text.size() ? text.size() : text.size() + 1);
	});
	// GetTempPath2W differs only for SYSTEM processes, which get a folder of their own; a program never runs as one here.
	const auto temporary_path = [&](ApiCall &call) {
		auto text = paths.temporary();
		const size_t capacity = call.u32(0);
		call.put_wide(call[1], text, capacity);
		call.ret(capacity > text.size() ? text.size() : text.size() + 1);
	};
	registry.add("GetTempPathW", 2, temporary_path);
	registry.add("GetTempPath2W", 2, temporary_path);
	// The classic form reports clusters of eight 512-byte sectors, each count clamped to what a 32-bit field holds.
	registry.add("GetDiskFreeSpaceW", 5, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		const auto resolved = call[0] ? resolve(call, call.wide(call[0])) : paths.resolve(paths.current());
		if (!resolved)
			return;
		struct statvfs info{};
		auto path = resolved->host;
		while (!std::filesystem::exists(path) && path.has_parent_path() && path != path.parent_path())
			path = path.parent_path();
		if (::statvfs(path.c_str(), &info)) {
			call.fail(error_of(errno));
			return;
		}
		constexpr uint64_t cluster = 8 * 512;
		const auto clamp = [](uint64_t value) { return uint32_t(std::min<uint64_t>(value, UINT32_MAX)); };
		if (call[1]) call.store<uint32_t>(call[1], 8);
		if (call[2]) call.store<uint32_t>(call[2], 512);
		if (call[3]) call.store<uint32_t>(call[3], clamp(uint64_t(info.f_bavail) * info.f_frsize / cluster));
		if (call[4]) call.store<uint32_t>(call[4], clamp(uint64_t(info.f_blocks) * info.f_frsize / cluster));
		call.ret(1);
	});
	// The volume of an open file, as GetVolumeInformationW and GetDiskFreeSpaceW describe it: an NTFS disk volume without a label.
	registry.add("NtQueryVolumeInformationFile", 5, [file_of](ApiCall &call) {
		constexpr uint32_t volume_class = 1, size_class = 3, device_class = 4, attribute_class = 5, full_size_class = 7;
		constexpr uint32_t invalid_handle = 0xc0000008U, length_mismatch = 0xc0000004U, buffer_overflow = 0x80000005U, invalid_class = 0xc0000003U;
		const size_t width = call.pointer_width();
		const auto finish = [&](uint32_t status, uint64_t information) {
			call.store_pointer(call[1], status);
			call.store_pointer(call[1] + width, information);
			call.ret(status);
		};
		const auto file = file_of(call[0]);
		if (!file) {
			call.ret(invalid_handle);
			return;
		}
		const uint32_t capacity = call.u32(3), kind = call.u32(4);
		struct statvfs info{};
		if ((kind == size_class || kind == full_size_class) && ::fstatvfs(file->descriptor, &info)) {
			finish(0xc0000001U, 0);
			return;
		}
		constexpr uint64_t cluster = 8 * 512;
		const uint64_t total = uint64_t(info.f_blocks) * info.f_frsize / cluster, available = uint64_t(info.f_bavail) * info.f_frsize / cluster;
		std::vector<uint8_t> bytes;
		size_t fixed = 0;
		const auto put = [&bytes](size_t at, const auto value) {
			if (bytes.size() < at + sizeof(value)) bytes.resize(at + sizeof(value));
			std::memcpy(bytes.data() + at, &value, sizeof(value));
		};
		const auto put_name = [&bytes](size_t at, std::u16string_view name) {
			bytes.resize(at + name.size() * 2);
			std::memcpy(bytes.data() + at, name.data(), name.size() * 2);
		};
		switch (kind) {
		case volume_class: {
			// Creation time, serial number, label length, object support, then the label. The serial is the host device's, as
			// GetFileInformationByHandle gives it: two host file systems are two volumes, which no hard link joins.
			struct stat metadata{};
			if (::fstat(file->descriptor, &metadata)) {
				finish(0xc0000001U, 0);
				return;
			}
			fixed = 18;
			put(0, uint64_t(0));
			put(8, uint32_t(metadata.st_dev));
			put(12, uint32_t(0));
			put(16, uint8_t(0));
			bytes.resize(fixed);
			break;
		}
		case size_class:
			fixed = 24;
			put(0, total);
			put(8, available);
			put(16, uint32_t(8));
			put(20, uint32_t(512));
			break;
		case device_class:
			// FILE_DEVICE_DISK, no characteristics.
			fixed = 8;
			put(0, uint32_t(7));
			put(4, uint32_t(0));
			break;
		case attribute_class:
			fixed = 12;
			put(0, uint32_t(0x0000000f));
			put(4, int32_t(255));
			put(8, uint32_t(8));
			put_name(12, u"NTFS");
			break;
		case full_size_class:
			fixed = 32;
			put(0, total);
			put(8, available);
			put(16, available);
			put(24, uint32_t(8));
			put(28, uint32_t(512));
			break;
		default:
			call.ret(invalid_class);
			return;
		}
		if (capacity < fixed) {
			finish(length_mismatch, 0);
			return;
		}
		// A name that does not fit is cut at the buffer's end.
		const size_t written = std::min<size_t>(bytes.size(), capacity);
		call.write(call[2], std::span<const uint8_t>(bytes.data(), written));
		finish(written < bytes.size() ? buffer_overflow : 0, written);
	});
	// What an open file is, by the classes programs ask for: its times and attributes, its sizes, its index on the volume, its name without
	// the drive, where it is read from, its mode and alignment, all of those at once, its attributes with a reparse tag, its identity on the
	// volume, and that it is neither case sensitive nor has extended attributes.
	registry.add("NtQueryInformationFile", 5, [file_of](ApiCall &call) {
		constexpr uint32_t invalid_handle = 0xc0000008U, length_mismatch = 0xc0000004U, buffer_overflow = 0x80000005U, invalid_class = 0xc0000003U;
		const size_t width = call.pointer_width();
		const auto finish = [&](uint32_t status, uint64_t information) {
			call.store_pointer(call[1], status);
			call.store_pointer(call[1] + width, information);
			call.ret(status);
		};
		const auto file = file_of(call[0]);
		struct stat metadata{};
		if (!file || ::fstat(file->descriptor, &metadata)) {
			call.ret(invalid_handle);
			return;
		}
		const auto basic = [&](std::vector<uint8_t> &bytes, size_t at) {
			put64(bytes, at, filetime(metadata.st_ctim));
			put64(bytes, at + 8, filetime(metadata.st_atim));
			put64(bytes, at + 16, filetime(metadata.st_mtim));
			put64(bytes, at + 24, filetime(metadata.st_ctim));
			put32(bytes, at + 32, handle_attributes(*file, metadata));
		};
		const auto standard = [&](std::vector<uint8_t> &bytes, size_t at) {
			put64(bytes, at, uint64_t(metadata.st_blocks) * 512);
			put64(bytes, at + 8, uint64_t(metadata.st_size));
			put32(bytes, at + 16, uint32_t(metadata.st_nlink));
			bytes[at + 20] = (file->flags & 0x04000000U) ? 1 : 0;
			bytes[at + 21] = S_ISDIR(metadata.st_mode) ? 1 : 0;
		};
		const auto position = [&] {
			const off_t at = S_ISDIR(metadata.st_mode) ? 0 : ::lseek(file->descriptor, 0, SEEK_CUR);
			return uint64_t(at < 0 ? 0 : at);
		};
		const auto name = file->dos_path.size() >= 2 && file->dos_path[1] == u':' ? file->dos_path.substr(2) : file->dos_path;
		const auto put_name = [&](std::vector<uint8_t> &bytes, size_t at) {
			bytes.resize(at + 4 + name.size() * 2);
			put32(bytes, at, uint32_t(name.size() * 2));
			std::memcpy(bytes.data() + at + 4, name.data(), name.size() * 2);
		};
		std::vector<uint8_t> bytes;
		size_t fixed = 0;
		switch (call.u32(4)) {
		case 4: fixed = 40; bytes.assign(fixed, 0); basic(bytes, 0); break;
		case 5: fixed = 24; bytes.assign(fixed, 0); standard(bytes, 0); break;
		case 6: fixed = 8; bytes.assign(fixed, 0); put64(bytes, 0, uint64_t(metadata.st_ino)); break;
		case 7: case 71: fixed = 4; bytes.assign(fixed, 0); break;
		case 9: fixed = 4; put_name(bytes, 0); break;
		case 14: fixed = 8; bytes.assign(fixed, 0); put64(bytes, 0, position()); break;
		case 16: case 17: fixed = 4; bytes.assign(fixed, 0); break;
		case 18:
			// Basic, standard, internal, extended attributes, access, position, mode, alignment, then the name.
			fixed = 100;
			bytes.assign(fixed, 0);
			basic(bytes, 0);
			standard(bytes, 40);
			put64(bytes, 64, uint64_t(metadata.st_ino));
			put64(bytes, 80, position());
			put_name(bytes, 96);
			break;
		case 35: fixed = 8; bytes.assign(fixed, 0); put32(bytes, 0, handle_attributes(*file, metadata)); if (file->link) put32(bytes, 4, 0xa000000cU); break;
		case 59:
			fixed = 24;
			bytes.assign(fixed, 0);
			put64(bytes, 0, uint64_t(metadata.st_dev));
			put64(bytes, 8, uint64_t(metadata.st_ino));
			break;
		default:
			call.ret(invalid_class);
			return;
		}
		const uint32_t capacity = call.u32(3);
		if (capacity < fixed) {
			finish(length_mismatch, 0);
			return;
		}
		// A name that does not fit is cut at the buffer's end.
		const size_t written = std::min<size_t>(bytes.size(), capacity);
		call.write(call[2], std::span<const uint8_t>(bytes.data(), written));
		finish(written < bytes.size() ? buffer_overflow : 0, written);
	});
	// NtSetInformationFile changes what SetFileInformationByHandle changes, for the classes libuv sets: FileBasicInformation,
	// FileDispositionInformation, FileEndOfFileInformation and FileDispositionInformationEx, each with its class there and the size of
	// its record. The result is the status, and the last error stays as it was.
	registry.add("NtSetInformationFile", 5, [&registry](ApiCall &call) {
		constexpr uint32_t invalid_class = 0xc0000003U, length_mismatch = 0xc0000004U;
		struct Class { uint32_t native, win32, size; };
		static constexpr Class classes[] = {{4, 0, 40}, {13, 4, 1}, {20, 6, 8}, {64, 21, 4}};
		const auto known = std::find_if(std::begin(classes), std::end(classes), [&](const Class &entry) { return entry.native == call.u32(4); });
		if (known == std::end(classes) || call.u32(3) < known->size) {
			call.ret(known == std::end(classes) ? invalid_class : length_mismatch);
			return;
		}
		const uint32_t before = call.last_error();
		uint32_t status = 0;
		// A record or a status block that is not the program's memory is an access violation.
		try {
			ApiCall inner(call.process, call.environment, {call[0], known->win32, call[2], call[3]});
			registry.handler("SetFileInformationByHandle")(inner);
			status = inner.result ? 0 : status_from_error(call.last_error());
			if (!status && call[1]) {
				call.store_pointer(call[1], 0);
				call.store_pointer(call[1] + call.pointer_width(), 0);
			}
		} catch (const ApiFault &) {
			status = 0xc0000005U;
		}
		call.set_last_error(before);
		call.ret(status);
	});
	// GetTempFileName: a zero unique value picks a free name and creates the file; any other value only forms the name.
	registry.add("GetTempFileNameW", 4, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		const auto directory = call.wide(call[0]);
		auto prefix = call.wide(call[1]);
		if (prefix.size() > 3)
			prefix.resize(3);
		const uint32_t requested = call.u32(2) & 0xffff;
		const auto name_for = [&](uint32_t unique) {
			static constexpr char digits[] = "0123456789abcdef";
			std::u16string name = directory;
			if (name.empty() || (name.back() != u'\\' && name.back() != u'/'))
				name.push_back(u'\\');
			name += prefix;
			bool started = false;
			for (int shift = 12; shift >= 0; shift -= 4) {
				const auto digit = (unique >> shift) & 15;
				if (digit || started || shift == 0) {
					name.push_back(char16_t(digits[digit]));
					started = true;
				}
			}
			return name + u".tmp";
		};
		uint32_t unique = requested;
		std::u16string name;
		if (requested) {
			name = name_for(unique);
		} else {
			static uint32_t counter = 0;
			for (unsigned tries = 0; tries < 0x10000; ++tries) {
				unique = ((::getpid() * 7919U) + (++counter) * 31U + tries) & 0xffff;
				if (!unique)
					continue;
				name = name_for(unique);
				const auto resolved = paths.resolve(name);
				if (!resolved) {
					call.fail(123);
					return;
				}
				if (!resolved->parent_exists) {
					call.fail(3);
					return;
				}
				const int descriptor = ::open(resolved->host.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
				if (descriptor >= 0) {
					::close(descriptor);
					break;
				}
				if (errno != EEXIST) {
					call.fail(error_of(errno));
					return;
				}
				name.clear();
			}
			if (name.empty()) {
				call.fail(80);
				return;
			}
		}
		if (name.size() >= 260) {
			call.fail(111);
			return;
		}
		call.put_wide(call[3], name, 260);
		call.ret(unique);
	});
	// There are no 8.3 aliases in the prefix, so the short form of an existing path is its own long form.
	registry.add("GetShortPathNameW", 3, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		const auto text = call.wide(call[0]);
		const auto resolved = resolve(call, text);
		if (!resolved)
			return;
		if (!resolved->exists) {
			call.fail(missing(*resolved));
			return;
		}
		const auto full = paths.full(text);
		const size_t capacity = call.u32(2);
		call.put_wide(call[1], full, capacity);
		call.ret(capacity > full.size() ? full.size() : full.size() + 1);
	});
	// SearchPath: the directories the caller lists, or else the program's, the current, the system ones and those of PATH. A name that says
	// where the file is, from a drive, the root or the current directory, is looked for only there.
	registry.add("SearchPathW", 6, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		auto file = call.wide(call[1]);
		if (file.empty()) {
			call.fail(87);
			return;
		}
		std::replace(file.begin(), file.end(), u'/', u'\\');
		if (call[2] && file.find(u'.', file.find_last_of(u'\\') + 1) == std::u16string::npos)
			file += call.wide(call[2]);
		const bool placed = (file.size() > 1 && file[1] == u':') || file.starts_with(u'\\') || file.starts_with(u".\\") || file.starts_with(u"..\\");
		std::vector<std::u16string> directories;
		if (placed) {
			directories.push_back({});
		} else if (call[0]) {
			directories = NativePaths::path_folders(call.wide(call[0], 32768));
		} else {
			const auto &image = context.launch.image_path;
			const auto slash = image.find_last_of(u'\\');
			if (slash != std::u16string::npos)
				directories.push_back(image.substr(0, slash));
			directories.push_back(paths.current());
			directories.push_back(u"C:\\Windows\\System32");
			directories.push_back(u"C:\\Windows");
			for (auto &folder : paths.search_folders())
				directories.push_back(std::move(folder));
		}
		for (const auto &directory : directories) {
			std::u16string candidate = directory;
			if (!placed && (candidate.empty() || candidate.back() != u'\\'))
				candidate.push_back(u'\\');
			candidate += file;
			const auto resolved = paths.resolve(candidate);
			if (!resolved || !resolved->exists || !std::filesystem::is_regular_file(resolved->host))
				continue;
			const auto full = paths.full(candidate);
			const size_t capacity = call.u32(3);
			if (capacity > full.size()) {
				call.put_wide(call[4], full, capacity);
				if (call[5]) {
					const auto slash = full.find_last_of(u'\\');
					call.store_pointer(call[5], call[4] + (slash == std::u16string::npos ? 0 : slash + 1) * 2);
				}
			}
			call.ret(capacity > full.size() ? full.size() : full.size() + 1);
			return;
		}
		call.fail(2);
	});
	registry.add("GetDiskFreeSpaceExW", 4, [&, resolve, missing, file_of, copy_file](ApiCall &call) {
		const auto resolved = call[0] ? resolve(call, call.wide(call[0])) : paths.resolve(paths.current());
		if (!resolved)
			return;
		struct statvfs info{};
		auto path = resolved->host;
		while (!std::filesystem::exists(path) && path.has_parent_path() && path != path.parent_path())
			path = path.parent_path();
		if (::statvfs(path.c_str(), &info)) {
			call.fail(error_of(errno));
			return;
		}
		if (call[1]) call.store<uint64_t>(call[1], uint64_t(info.f_bavail) * info.f_frsize);
		if (call[2]) call.store<uint64_t>(call[2], uint64_t(info.f_blocks) * info.f_frsize);
		if (call[3]) call.store<uint64_t>(call[3], uint64_t(info.f_bfree) * info.f_frsize);
		call.ret(1);
	});
	// GetDiskSpaceInformation(path, information): the disk in clusters, with an HRESULT for an answer.
	registry.add("GetDiskSpaceInformationW", 2, [&](ApiCall &call) {
		constexpr uint32_t sector = 512, sectors = 8, no_such_path = 0xd000003aU, no_such_name = 0xd0000034U, wrong_parameter = 0xd000000dU;
		if (!call[1]) {
			call.ret(wrong_parameter);
			return;
		}
		const auto name = call[0] ? call.wide(call[0]) : paths.current();
		if (name.empty()) {
			call.ret(0x80070000U | 3);
			return;
		}
		const auto resolved = paths.resolve(name);
		if (!resolved || !resolved->exists) {
			call.ret(resolved ? no_such_name : no_such_path);
			return;
		}
		struct statvfs info{};
		if (::statvfs(resolved->host.c_str(), &info)) {
			call.ret(0x80070000U | error_of(errno));
			return;
		}
		constexpr uint64_t cluster = uint64_t(sector) * sectors;
		const uint64_t all = uint64_t(info.f_blocks) * info.f_frsize / cluster, left = uint64_t(info.f_bfree) * info.f_frsize / cluster,
			mine = uint64_t(info.f_bavail) * info.f_frsize / cluster;
		// The actual room and the caller's, each in all, left and not to be had; what is used; what the system holds back.
		const std::array<uint64_t, 11> units{all, left, 0, all, mine, 0, all - left, left - mine, 0, 0, 0};
		for (size_t index = 0; index < units.size(); ++index)
			call.store<uint64_t>(call[1] + 8 * index, units[index]);
		call.store<uint32_t>(call[1] + 88, sectors);
		call.store<uint32_t>(call[1] + 92, sector);
		call.ret(0);
	});
	const auto find_first = [&](ApiCall &call, uint64_t name_argument, uint64_t data_argument) {
		call.ret(invalid_handle);
		const auto pattern_text = call.wide(call[name_argument]);
		const auto path = paths.full(pattern_text);
		if (path.empty()) {
			call.set_last_error(123);
			return;
		}
		const auto slash = path.find_last_of(u'\\');
		const auto directory = path.substr(0, slash == 2 ? 3 : slash);
		const auto pattern = path.substr(slash + 1);
		const auto resolved = paths.resolve(directory);
		if (!resolved || !resolved->exists) {
			call.set_last_error(3);
			return;
		}
		// A name that ends in a backslash names no entry: Windows finds nothing, even when it is a directory.
		if (pattern.empty()) {
			call.set_last_error(2);
			return;
		}
		auto found = std::make_shared<FindObject>();
		const bool wild = pattern.find_first_of(u"*?<>") != pattern.npos;
		std::unique_ptr<DIR, int (*)(DIR *)> listing(nullptr, ::closedir);
		std::vector<NativePaths::Entry> names;
		if (wild) {
			const int listed = open_host(resolved->host, O_RDONLY | O_DIRECTORY);
			listing.reset(listed < 0 ? nullptr : ::fdopendir(listed));
			if (!listing) {
				const int error = errno;
				if (listed >= 0)
					::close(listed);
				call.set_last_error(error_of(error));
				return;
			}
			auto listed_names = paths.entries(resolved->host, listing.get(), [&](std::u16string_view name) {
				return (directory.size() > 3 || (name != u"." && name != u"..")) && wildcard(pattern, name);
			});
			if (listed_names)
				names = std::move(*listed_names);
		} else {
			const auto target = paths.resolve(path);
			if (target && target->exists)
				names.push_back({from_utf8(target->host.filename().string()), target->host});
		}
		// Sorted by their upper-case spelling, made once for each name rather than at each comparison.
		std::vector<std::pair<std::u16string, size_t>> order;
		order.reserve(names.size());
		for (const auto &[name, host] : names) {
			auto folded = name;
			for (auto &character : folded)
				character = upper_case(character);
			order.emplace_back(std::move(folded), order.size());
		}
		std::sort(order.begin(), order.end());
		found->entries = entries_of(names, order, listing ? ::dirfd(listing.get()) : -1, resolved->host);
		if (found->entries.empty()) {
			call.set_last_error(wild ? 2 : (paths.resolve(path) && paths.resolve(path)->parent_exists ? 2 : 3));
			return;
		}
		std::array<uint8_t, GuestListing::entry_size> first;
		put_find_data(first, found->entries[0]);
		call.write(call[data_argument], first);
		found->next = 1;
		// Search handles take no security attributes; the fourth argument of FindFirstFileExW is the search operation.
		const auto made = objects.add_object(found);
		call.ret(made.status ? invalid_handle : made.value);
		call.set_last_error(0);
	};
	registry.add("FindFirstFileW", 2, [find_first](ApiCall &call) { find_first(call, 0, 1); });
	registry.add("FindFirstFileExW", 6, [find_first](ApiCall &call) {
		if (call.u32(1) > 1 || call.u32(3) > 2) {
			call.fail(87, invalid_handle);
			return;
		}
		find_first(call, 0, 2);
	});
	registry.add("FindNextFileW", 2, [&, resolve, missing, file_of, copy_file, find_first](ApiCall &call) {
		const auto found = call.alone ? std::dynamic_pointer_cast<FindObject>(objects.object_alone(call[0], 0)) : objects.object_as<FindObject>(call[0]);
		if (!found && call.alone)
			throw ApiNeedsTurn{};
		if (!found) {
			call.fail(6);
			return;
		}
		std::lock_guard taking(found->taking);
		// The entries the guest took itself since the last call come first.
		const bool more = bool(found->lent);
		if (uint32_t count = 0; found->lent) {
			const bool whole = found->lent->taken(count);
			found->next += count;
			if (!whole)
				found->lent.reset();
		}
		if (found->next >= found->entries.size()) {
			call.fail(18);
			return;
		}
		std::array<uint8_t, GuestListing::entry_size> entry;
		put_find_data(entry, found->entries[found->next]);
		call.write(call[1], entry);
		++found->next;
		call.ret(1);
		// The next ones are laid out for the guest: a few for a program that may stop at one of the first, then as many as fit.
		const size_t left = std::min(found->entries.size() - found->next, more ? GuestListing::capacity : size_t(16));
		if (!left || (!more && !(found->lent = GuestListing::open(call.process, call[0]))) || !found->lent)
			return;
		for (size_t at = 0; at < left; ++at)
			put_find_data(std::span<uint8_t, GuestListing::entry_size>(found->lent->entries() + at * GuestListing::entry_size,
				GuestListing::entry_size), found->entries[found->next + at]);
		found->lent->offer(uint32_t(left));
		GuestListing::join(call.process);
	});
	registry.add("FindClose", 1, [&, resolve, missing, file_of, copy_file, find_first](ApiCall &call) {
		if (!objects.object_as<FindObject>(call[0]) && !is_name_search(objects, call[0])) {
			call.fail(6);
			return;
		}
		objects.close(call[0]);
		call.ret(1);
	});
	// FILE_NOTIFY_CHANGE_* filters: names (1, 2), attributes (4), size (8), last write (0x10), last access (0x20), creation (0x40) and
	// security (0x100).
	registry.add("FindFirstChangeNotificationW", 3, [&, resolve, missing](ApiCall &call) {
		const uint32_t filter = call.u32(2);
		call.ret(invalid_handle);
		if (!filter || (filter & ~0x17fU)) {
			call.set_last_error(87);
			return;
		}
		const auto resolved = resolve(call, call.wide(call[0]));
		if (!resolved)
			return;
		std::error_code error;
		if (!std::filesystem::is_directory(resolved->host, error)) {
			call.set_last_error(resolved->exists ? 267 : missing(*resolved));
			return;
		}
		// As ReadDirectoryChangesW: a host folder the program only passes through on the way to a grant cannot be watched.
		if (!paths.in_prefix(resolved->host) && sandbox().access(resolved->host) == Sandbox::Access::traverse) {
			call.set_last_error(5);
			return;
		}
		uint32_t mask = IN_ONLYDIR;
		if (filter & 3)
			mask |= IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF;
		if (filter & 0x104)
			mask |= IN_ATTRIB;
		if (filter & 0x18)
			mask |= IN_MODIFY | IN_CLOSE_WRITE;
		if (filter & 0x20)
			mask |= IN_ACCESS;
		if (filter & 0x40)
			mask |= IN_CREATE;
		const int descriptor = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (descriptor < 0) {
			call.set_last_error(8);
			return;
		}
		auto object = std::make_shared<ChangeNotificationObject>(descriptor);
		if (::inotify_add_watch(descriptor, resolved->host.c_str(), mask) < 0) {
			call.set_last_error(error_of(errno, false));
			return;
		}
		// inotify watches one directory: the tree is the directories found below it now, as many as the host's watch limit leaves room for.
		if (uint32_t(call[1]) & 0xff) {
			for (std::filesystem::recursive_directory_iterator walk(resolved->host, std::filesystem::directory_options::skip_permission_denied, error), end;
				!error && walk != end; walk.increment(error))
				if (walk->is_directory(error) && !walk->is_symlink(error) && ::inotify_add_watch(descriptor, walk->path().c_str(), mask) < 0)
					break;
		}
		const auto made = objects.add_object(object);
		if (made.status) {
			call.set_last_error(4);
			return;
		}
		call.ret(made.value);
	});
	registry.add("FindNextChangeNotification", 1, [&](ApiCall &call) {
		const auto object = objects.object_as<ChangeNotificationObject>(call[0]);
		if (!object) {
			call.fail(6);
			return;
		}
		object->take_changes();
		call.ret(1);
	});
	registry.add("FindCloseChangeNotification", 1, [&](ApiCall &call) {
		if (!objects.object_as<ChangeNotificationObject>(call[0])) {
			call.fail(6);
			return;
		}
		objects.close(call[0]);
		call.ret(1);
	});
	// The changes made in a directory, as FILE_NOTIFY_INFORMATION records. A synchronous handle waits for the first change; an
	// overlapped call returns at once and reports through the OVERLAPPED and the handle's completion port. Closing the handle ends a
	// waiting call as aborted. A completion routine is not supported.
	// ReadDirectoryChangesExW names the kind of records it wants last.
	const auto read_changes = [&context, file_of](ApiCall &call, bool extended) {
		constexpr uint32_t aborted = 995;
		const auto file = file_of(call[0]);
		const uint32_t filter = call.u32(4);
		if (!file) {
			call.fail(6);
			return;
		}
		if (!file->directory || !filter || (filter & ~0x17fU) || !call[1] || call[7]) {
			call.fail(call[7] ? 50 : 87);
			return;
		}
		// Watching takes the right to list the folder (FILE_LIST_DIRECTORY), which a host folder the program only passes through on the
		// way to a grant never gives.
		if (!(context.objects.access_of(call[0]) & (0x80000000U | 0x10000000U | 0x02000000U | 0x1U)) ||
			(!context.paths.in_prefix(file->path) && sandbox().access(file->path) == Sandbox::Access::traverse)) {
			call.fail(5);
			return;
		}
		if (!file->directory_watch) {
			const int descriptor = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
			if (descriptor < 0) {
				call.fail(8);
				return;
			}
			auto watch = std::make_shared<DirectoryWatch>(descriptor, file->path);
			watch->tree = uint32_t(call[3]) & 0xff;
			watch->watch({});
			file->directory_watch = watch;
		}
		const auto watch = file->directory_watch;
		watch->filter = filter;
		const uint64_t buffer = call[1], overlapped = call[6];
		const uint32_t capacity = call.u32(2);
		if (!overlapped) {
			HostWait waiting;
			context.threads.block([watch] {
				watch->gather();
				return watch->ready();
			}, std::nullopt);
			const auto records = watch->take(capacity, extended);
			call.write(buffer, records);
			if (call[5])
				call.store<uint32_t>(call[5], uint32_t(records.size()));
			call.ret(1);
			return;
		}
		const size_t width = call.pointer_width();
		call.store_pointer(overlapped, 0x103);
		call.store_pointer(overlapped + width, 0);
		std::weak_ptr<FileObject> handle = file;
		auto port = file->port;
		const uint64_t key = file->key;
		context.reactor->add([&context, handle, watch, port, key, buffer, capacity, overlapped, width, extended]() {
			const auto file = handle.lock();
			if (!file || file->directory_watch != watch) {
				finish_pending_io(context, port, key, overlapped, width, aborted, 0);
				return true;
			}
			watch->gather();
			if (!watch->ready())
				return false;
			const auto records = watch->take(capacity, extended);
			context.process.write_memory(buffer, records);
			// The port is the one bound when the change arrives: a program may bind it after starting the wait.
			finish_pending_io(context, file->port, file->key, overlapped, width, 0, records.size());
			return true;
		}, watch->descriptor, short(POLLIN));
		call.ret(1);
	};
	registry.add("ReadDirectoryChangesW", 8, [read_changes](ApiCall &call) { read_changes(call, false); });
	registry.add("ReadDirectoryChangesExW", 9, [read_changes](ApiCall &call) {
		constexpr uint32_t basic = 1, extended = 2;
		if (call.u32(8) == basic || call.u32(8) == extended)
			read_changes(call, call.u32(8) == extended);
		else
			call.fail(87);
	});
	// ---- the comm functions, for COM ports opened on serial devices ----
	const auto serial_of = [&, file_of](ApiCall &call) -> std::shared_ptr<FileObject> {
		if (std::getenv("RAVEN_TRACE_SERIAL"))
			std::fprintf(stderr, "serial: %s(%llx)\n", api_in_progress ? api_in_progress : "?", static_cast<unsigned long long>(call[0]));
		auto file = file_of(call[0]);
		if (!file || !file->serial) {
			call.fail(6);  // ERROR_INVALID_HANDLE
			return nullptr;
		}
		return file;
	};
	// DCB: DCBlength, BaudRate, the flag bits, wReserved, XonLim, XoffLim, ByteSize, Parity, StopBits, XonChar, XoffChar, ErrorChar,
	// EofChar, EvtChar, wReserved1: 28 bytes.
	registry.add("GetCommState", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		std::vector<uint8_t> dcb;
		{
			std::lock_guard guard(file->serial->lock);
			dcb = file->serial->dcb;
		}
		if (dcb.size() != 28) {
			dcb.assign(28, 0);
			termios mode{};
			::tcgetattr(file->descriptor, &mode);
			const uint32_t length = 28, baud = serial_baud(::cfgetospeed(&mode)), flags = 1 | (1 << 4) | (1 << 12);
			std::memcpy(&dcb[0], &length, 4);
			std::memcpy(&dcb[4], &baud, 4);
			std::memcpy(&dcb[8], &flags, 4);
			const auto size = mode.c_cflag & CSIZE;
			dcb[18] = size == CS5 ? 5 : size == CS6 ? 6 : size == CS7 ? 7 : 8;
			dcb[19] = !(mode.c_cflag & PARENB) ? 0 : (mode.c_cflag & PARODD) ? 1 : 2;
			dcb[20] = (mode.c_cflag & CSTOPB) ? 2 : 0;
			dcb[21] = 0x11;
			dcb[22] = 0x13;
		}
		call.write(call[1], dcb);
		call.ret(1);
	});
	registry.add("SetCommState", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		auto dcb = call.read(call[1], 28);
		uint32_t baud = 0, flags = 0;
		std::memcpy(&baud, &dcb[4], 4);
		std::memcpy(&flags, &dcb[8], 4);
		if (dcb[18] < 5 || dcb[18] > 8 || dcb[19] > 4 || dcb[20] > 2)
			return call.fail(87);
		termios mode{};
		if (::tcgetattr(file->descriptor, &mode) == 0) {
			::cfmakeraw(&mode);
			mode.c_cflag |= CLOCAL | CREAD;
			mode.c_cflag &= ~(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS);
			mode.c_cflag |= dcb[18] == 5 ? CS5 : dcb[18] == 6 ? CS6 : dcb[18] == 7 ? CS7 : CS8;
			if (dcb[19] == 1 || dcb[19] == 2)
				mode.c_cflag |= PARENB | (dcb[19] == 1 ? PARODD : 0);
			if (dcb[20])
				mode.c_cflag |= CSTOPB;
			if (flags & (1 << 2))
				mode.c_cflag |= CRTSCTS;
			mode.c_iflag &= ~(IXON | IXOFF);
			if (flags & (1 << 8)) mode.c_iflag |= IXON;
			if (flags & (1 << 9)) mode.c_iflag |= IXOFF;
			::cfsetispeed(&mode, serial_speed(baud));
			::cfsetospeed(&mode, serial_speed(baud));
			::tcsetattr(file->descriptor, TCSANOW, &mode);
		}
		std::lock_guard guard(file->serial->lock);
		file->serial->dcb = std::move(dcb);
		call.ret(1);
	});
	registry.add("GetCommTimeouts", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		std::lock_guard guard(file->serial->lock);
		call.write(call[1], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(file->serial->timeouts), 20));
		call.ret(1);
	});
	registry.add("SetCommTimeouts", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		const auto values = call.read(call[1], 20);
		std::lock_guard guard(file->serial->lock);
		std::memcpy(file->serial->timeouts, values.data(), 20);
		call.ret(1);
	});
	registry.add("SetCommMask", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		std::lock_guard guard(file->serial->lock);
		file->serial->mask = call.u32(1);
		call.ret(1);
	});
	registry.add("GetCommMask", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		std::lock_guard guard(file->serial->lock);
		call.store<uint32_t>(call[1], file->serial->mask);
		call.ret(1);
	});
	// WaitCommEvent(hFile, lpEvtMask, lpOverlapped): EV_RXCHAR (1) when bytes are waiting; the other events never come here. A wait on an
	// overlapped handle completes from the reactor; SetCommMask(0) or closing the handle ends it with no event.
	registry.add("WaitCommEvent", 3, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		const uint64_t events = call[1], overlapped = call[2];
		const size_t width = call.pointer_width();
		const auto port = file->serial;
		const int descriptor = file->descriptor;
		uint32_t mask;
		{
			std::lock_guard guard(port->lock);
			mask = port->mask;
		}
		if (!mask)
			return call.fail(87);
		const auto arrived = [port, descriptor] {
			std::lock_guard guard(port->lock);
			return !port->mask || ((port->mask & 1) && serial_waiting(descriptor));
		};
		const auto report = [port, descriptor] {
			std::lock_guard guard(port->lock);
			return (port->mask & 1) && serial_waiting(descriptor) ? 1U : 0U;
		};
		const bool asynchronous = (file->flags & 0x40000000U) && overlapped;
		if (!asynchronous && !arrived()) {
			HostWait waiting;
			context.threads.block(arrived, std::nullopt, false, true);
		}
		if (arrived()) {
			if (events) call.store<uint32_t>(events, report());
			if (asynchronous)
				complete_file_io(context, *file, overlapped, width, 0, 0);
			return call.ret(1);
		}
		call.store_pointer(overlapped, 0x103);
		call.store_pointer(overlapped + width, 0);
		std::weak_ptr<FileObject> handle = file;
		context.reactor->add([&context = context, handle, arrived, report, events, overlapped, width]() {
			const auto file = handle.lock();
			if (!file)
				return true;
			if (!arrived())
				return false;
			const uint32_t value = report();
			if (events)
				context.process.write_memory(events, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&value), 4));
			finish_pending_io(context, file->port, file->key, overlapped, width, 0, 0);
			return true;
		}, descriptor, short(POLLIN));
		call.fail(997, 0);
	});
	// ClearCommError(hFile, lpErrors, lpStat): no errors; COMSTAT { flags, cbInQue, cbOutQue }.
	registry.add("ClearCommError", 3, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		if (call[1]) call.store<uint32_t>(call[1], 0);
		if (call[2]) {
			int out = 0;
			::ioctl(file->descriptor, TIOCOUTQ, &out);
			call.store<uint32_t>(call[2], 0);
			call.store<uint32_t>(call[2] + 4, serial_waiting(file->descriptor));
			call.store<uint32_t>(call[2] + 8, out > 0 ? uint32_t(out) : 0);
		}
		call.ret(1);
	});
	registry.add("PurgeComm", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		const auto flags = call.u32(1);
		const bool input = flags & 0xA, output = flags & 0x5;  // PURGE_RXABORT|PURGE_RXCLEAR, PURGE_TXABORT|PURGE_TXCLEAR
		if (input || output)
			::tcflush(file->descriptor, input && output ? TCIOFLUSH : input ? TCIFLUSH : TCOFLUSH);
		call.ret(1);
	});
	registry.add("SetupComm", 3, [&, serial_of](ApiCall &call) {
		if (serial_of(call)) call.ret(1);
	});
	// EscapeCommFunction: SETRTS 3, CLRRTS 4, SETDTR 5, CLRDTR 6, SETBREAK 8, CLRBREAK 9. A device without modem lines (a pseudo
	// terminal) takes them as done.
	registry.add("EscapeCommFunction", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		int bits = 0;
		switch (call.u32(1)) {
		case 3: bits = TIOCM_RTS; ::ioctl(file->descriptor, TIOCMBIS, &bits); break;
		case 4: bits = TIOCM_RTS; ::ioctl(file->descriptor, TIOCMBIC, &bits); break;
		case 5: bits = TIOCM_DTR; ::ioctl(file->descriptor, TIOCMBIS, &bits); break;
		case 6: bits = TIOCM_DTR; ::ioctl(file->descriptor, TIOCMBIC, &bits); break;
		case 8: ::ioctl(file->descriptor, TIOCSBRK); break;
		case 9: ::ioctl(file->descriptor, TIOCCBRK); break;
		case 1: case 2: case 7: break;  // SETXOFF, SETXON, RESETDEV
		default: return call.fail(87);
		}
		call.ret(1);
	});
	for (const auto *name : {"SetCommBreak", "ClearCommBreak"}) {
		const bool set = name[0] == 'S';
		registry.add(name, 1, [&, serial_of, set](ApiCall &call) {
			const auto file = serial_of(call);
			if (!file) return;
			::ioctl(file->descriptor, set ? TIOCSBRK : TIOCCBRK);
			call.ret(1);
		});
	}
	// GetCommModemStatus: MS_CTS_ON 0x10, MS_DSR_ON 0x20, MS_RING_ON 0x40, MS_RLSD_ON 0x80.
	registry.add("GetCommModemStatus", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		int lines = 0;
		uint32_t status = 0;
		if (::ioctl(file->descriptor, TIOCMGET, &lines) == 0)
			status = ((lines & TIOCM_CTS) ? 0x10 : 0) | ((lines & TIOCM_DSR) ? 0x20 : 0) | ((lines & TIOCM_RI) ? 0x40 : 0) |
				((lines & TIOCM_CD) ? 0x80 : 0);
		if (call[1]) call.store<uint32_t>(call[1], status);
		call.ret(1);
	});
	// GetCommProperties: an RS-232 port (PST_RS232) with the usual capabilities.
	registry.add("GetCommProperties", 2, [&, serial_of](ApiCall &call) {
		const auto file = serial_of(call);
		if (!file) return;
		std::vector<uint8_t> properties(64, 0);
		const auto put16 = [&](size_t at, uint16_t value) { std::memcpy(&properties[at], &value, 2); };
		const auto put32 = [&](size_t at, uint32_t value) { std::memcpy(&properties[at], &value, 4); };
		put16(0, 64);              // wPacketLength
		put16(2, 2);               // wPacketVersion
		put32(4, 1);               // dwServiceMask: SP_SERIALCOMM
		put32(12, 4096);           // dwMaxTxQueue
		put32(16, 4096);           // dwMaxRxQueue
		put32(20, 0x10000000);     // dwMaxBaud: BAUD_USER
		put32(24, 1);              // dwProvSubType: PST_RS232
		put32(28, 0xFF);           // dwProvCapabilities
		put32(32, 0x7F);           // dwSettableParams
		put32(36, 0x1006FFFF);     // dwSettableBaud
		put16(40, 0xF);            // wSettableData: 5 to 8 bits
		put16(42, 0x1F07);         // wSettableStopParity
		put32(44, 4096);           // dwCurrentTxQueue
		put32(48, 4096);           // dwCurrentRxQueue
		call.write(call[1], properties);
		call.ret(1);
	});
	registry.add("GetDriveTypeW", 1, [&, resolve, missing, file_of, copy_file, find_first](ApiCall &call) {
		// DRIVE_FIXED for the prefix's drives, DRIVE_NO_ROOT_DIR for letters without a mapping. Z: shows the host's whole file system, a
		// share rather than a disk of this machine: DRIVE_REMOTE, so installers looking for the fixed disk with the most room stay off it.
		const auto name = call[0] ? paths.full(call.wide(call[0])) : paths.current();
		const auto root = paths.resolve(name);
		call.ret(!root || !root->exists ? 1 : !name.empty() && upper_case(name[0]) == u'Z' ? 4 : 3);
	});
	registry.add("DuplicateHandle", 7, [&, resolve, missing, file_of, find_first, copy_file](ApiCall &call) {
		constexpr uint64_t current = UINT64_MAX;
		constexpr uint32_t same_access = 0x2, close_source = 0x1;
		// DUPLICATE_CLOSE_SOURCE closes a handle of this process whatever else happens, failures included: programs (Go's process
		// start among them) close handles with no target process at all this way.
		struct CloseSource {
			NativeObjects &objects;
			uint64_t handle;
			bool wanted;
			~CloseSource() { if (wanted) objects.close(handle); }
		} close_after{objects, call[1], (call.u32(6) & close_source) && call[1] != UINT64_MAX && call[1] != UINT64_MAX - 1 &&
			(call[0] == current || objects.object_as<SelfProcessObject>(call[0]) != nullptr)};
		const auto source_process = call[0] == current ? nullptr : objects.object(call[0]);
		const auto target_process = call[2] == current ? nullptr : objects.object(call[2]);
		for (const auto handle : {call[0], call[2]}) {
			if (handle == current) continue;
			const auto &object = handle == call[0] ? source_process : target_process;
			if (!object || object->type_name() != u"Process") { call.fail(6); return; }
			if (!(objects.access_of(handle) & 0x40)) { call.fail(5); return; }
		}
		if (call[3]) {
			const auto previous = call.read(call[3], call.pointer_width());
			call.write(call[3], previous);
		}
		const bool from_self = call[0] == current || objects.object_as<SelfProcessObject>(call[0]);
		const bool to_self = call[2] == current || objects.object_as<SelfProcessObject>(call[2]);
		std::optional<uint32_t> typed_rights;
		const auto source = from_self ? objects.object(call[1]) : nullptr;
		const bool token = std::dynamic_pointer_cast<AccessToken>(source) != nullptr;
		const bool event = source && source->type_name() == u"Event";
		const bool mutant = source && source->type_name() == u"Mutant";
		if ((token || event || mutant) && !(call.u32(6) & same_access)) {
			const auto requested = token ? token_access(call.u32(4)) : event ? event_access(call.u32(4)) : mutex_access(call.u32(4));
			const uint32_t held = objects.access_of(call[1]);
			if (!requested) {
				call.fail(87);
				return;
			}
			typed_rights = call.u32(4) & 0x02000000U ? held : *requested;
		}
		// The channel to the process a handle names: a child of this one, the parent that started it, or else the channel every process
		// of the prefix keeps for the others (a program and the client that started it from further up, as Steam's games do).
		const auto channel_of = [&](uint64_t handle) -> HandleChannel * {
			const auto process = objects.object_as<ProcessObject>(handle);
			if (!process)
				return nullptr;
			if (process->channel)
				return process->channel.get();
			if (process->foreign && process->pid == ::getppid())
				if (auto *parent = parent_channel())
					return parent;
			return process->exited() ? nullptr : process_request_channel(process->pid).get();
		};
		// The current-process pseudo handle stands for the process itself, the current-thread one for the calling thread, wherever the
		// copy goes: a process hands another a handle to itself this way.
		const auto pseudo_object = [&]() -> std::shared_ptr<KernelObject> {
			if (call[1] == current)
				return std::make_shared<SelfProcessObject>();
			if (call[1] == current - 1 && call[0] == current)
				return std::make_shared<ThreadObject>(context.threads.find(context.threads.current_id()));
			return nullptr;
		};
		if (from_self && !to_self) {
			// A handle for another process travels over the channel to it and has a value there that the sender chose.
			auto *channel = channel_of(call[2]);
			const auto pseudo = pseudo_object();
			const auto object = pseudo ? pseudo : objects.object(call[1]);
			InheritedHandle record;
			if (!channel || !object || !object->describe(record)) {
				call.fail(50);
				return;
			}
			record.handle_access = typed_rights.value_or(objects.access_of(call[1]));
			// A pseudo handle holds every right to its process or thread; the copy holds them all or the ones asked for.
			if (pseudo)
				record.handle_access = (call.u32(6) & same_access) || (call.u32(4) & (0x10000000U | 0x02000000U)) ? pseudo->default_access() :
					call.u32(4);
			const auto made = channel->send(objects, context.threads, std::move(record), call.u32(5));
			if (made.status || !made.value) {
				call.fail(made.status == 0xc000009aU ? 8 : made.status == 0xc0000008U ? 6 : 50);
				return;
			}
			if (call[3])
				call.store_pointer(call[3], made.value);
			call.ret(1);
			return;
		}
		if (!from_self) {
			// A handle of another process is asked for over the channel to it; it can only come to this process.
			auto *channel = channel_of(call[0]);
			if (!channel || !to_self) {
				call.fail(50);
				return;
			}
			uint32_t access = 0;
			const auto object = channel->fetch(objects, context.threads, call[1], call.u32(6) & close_source, access);
			if (!object) {
				call.fail(6);
				return;
			}
			uint32_t granted = (call.u32(6) & same_access) || !call.u32(4) ? access : call.u32(4);
			if ((std::dynamic_pointer_cast<AccessToken>(object) || object->type_name() == u"Event" || object->type_name() == u"Mutant") && !(call.u32(6) & same_access)) {
				const auto requested = object->type_name() == u"Event" ? event_access(call.u32(4)) :
					object->type_name() == u"Mutant" ? mutex_access(call.u32(4)) : token_access(call.u32(4));
				if (!requested) {
					call.fail(87);
					return;
				}
				granted = call.u32(4) & 0x02000000U ? access : *requested;
			}
			const auto made = objects.add_object(object);
			if (made.status) {
				call.fail(4);
				return;
			}
			objects.set_access(made.value, granted);
			if (call.u32(5))
				objects.set_inherit(made.value, true);
			if (call[3])
				call.store_pointer(call[3], made.value);
			call.ret(1);
			return;
		}
		if (!call[3] && !(call.u32(6) & close_source)) {
			call.fail(87);
			return;
		}
		// The current-thread pseudo handle duplicates into a real handle to the calling thread; the current-process one into the process itself.
		std::optional<uint32_t> narrowed = typed_rights;
		const bool section = std::dynamic_pointer_cast<SectionObject>(source) != nullptr;
		const auto type = source ? source->type_name() : std::u16string_view();
		const bool scoped_access = section || type == u"IoCompletion" || type == u"IoCompletionReserve" ||
			type == u"WaitCompletionPacket" || type == u"ALPC Port";
		if (scoped_access && !(call.u32(6) & same_access)) {
			// A copy cannot carry rights the original lacks; asking for them is refused.
			const uint32_t held = objects.access_of(call[1]);
			uint32_t wanted = call.u32(4);
			if (wanted & (0x10000000U | 0x02000000U))
				wanted = held;
			if (wanted & ~held) {
				if (section && std::getenv("RAVEN_TRACE_FAIL"))
					std::fprintf(stderr, "raven: section handle %llx holds %x, a copy asked for %x\n", (unsigned long long)call[1], held, wanted);
				call.fail(5);
				return;
			}
			narrowed = wanted;
		} else if (!typed_rights && !(call.u32(6) & same_access) && call[1] < UINT64_MAX - 1) {
			// Any other copy holds the rights it asks for; asking for everything gives what the original holds.
			const uint32_t wanted = call.u32(4);
			narrowed = wanted & (0x10000000U | 0x02000000U) ? objects.access_of(call[1]) : wanted;
		}
		const auto pseudo = pseudo_object();
		const auto made = pseudo ? objects.add_object(pseudo) : objects.duplicate(call[1], narrowed);
		if (made.status) {
			call.fail(6);
			return;
		}
		if (call.u32(5))
			objects.set_inherit(made.value, true);
		if (call[3])
			call.store_pointer(call[3], made.value);
		call.ret(1);
	});
	// NtDuplicateObject takes the arguments of DuplicateHandle, with OBJ_INHERIT among the attributes, and answers with a status.
	registry.add("NtDuplicateObject", 7, [duplicate = registry.handler("DuplicateHandle")](ApiCall &call) {
		ApiCall inner(call.process, call.environment, {call[0], call[1], call[2], call[3], call[4], (call.u32(5) & 0x2) ? 1u : 0u, call[6]});
		duplicate(inner);
		if (inner.result) {
			call.ret(0);
			return;
		}
		switch (inner.last_error()) {
		case 5: call.ret(0xc0000022U); break;
		case 6: call.ret(0xc0000008U); break;
		case 8: call.ret(0xc000009aU); break;
		case 87: call.ret(0xc000000dU); break;
		case 50: call.ret(0xc00000bbU); break;
		default: call.ret(0xc0000001U); break;
		}
	});
	// Power requests keep the machine awake while a program works, as during a download; the host's own power management decides here, so a
	// request is a handle that setting and clearing accept.
	registry.add("PowerCreateRequest", 1, [&objects](ApiCall &call) {
		const auto made = objects.create_event(0x1f0003, 0, false);
		if (made.status) {
			call.fail(8, UINT64_MAX);
			return;
		}
		call.ret(made.value);
	});
	for (const char *name : {"PowerSetRequest", "PowerClearRequest"})
		registry.add(name, 2, [](ApiCall &call) { call.ret(1); });
	// Kernel transactions: a transaction is a handle the transacted file calls name, committed or rolled back at the end. The calls here
	// take effect at once, as they do when no transaction is given, so committing succeeds and rolling back leaves what was done.
	registry.add("CreateTransaction", 7, [&objects](ApiCall &call) {
		const auto made = objects.create_event(0x1f0003, 0, false);
		if (made.status) {
			call.fail(8, UINT64_MAX);
			return;
		}
		call.ret(made.value);
	});
	for (const char *name : {"CommitTransaction", "CommitTransactionAsync", "RollbackTransaction", "RollbackTransactionAsync"})
		registry.add(name, 1, [](ApiCall &call) { call.ret(1); });
	register_file_names_api(registry, context);
	// Each transacted file call is its plain form without the transaction, and each file call of an app (fileapifromapp.h) its plain form
	// under the app's access, which the sandbox decides here as for any program: (name, plain form, its arguments taken from the first ones).
	struct Transacted {
		const char *name, *plain;
		size_t arguments;
		std::vector<size_t> from;
	};
	const Transacted transacted[] = {
		{"CreateFileTransactedW", "CreateFileW", 10, {0, 1, 2, 3, 4, 5, 6}},
		{"DeleteFileTransactedW", "DeleteFileW", 2, {0}},
		{"MoveFileTransactedW", "MoveFileExW", 6, {0, 1, 4}},
		{"CopyFileTransactedW", "CopyFileExW", 7, {0, 1, 2, 3, 4, 5}},
		{"CreateDirectoryTransactedW", "CreateDirectoryW", 4, {1, 2}},
		{"RemoveDirectoryTransactedW", "RemoveDirectoryW", 2, {0}},
		{"GetFileAttributesTransactedW", "GetFileAttributesExW", 4, {0, 1, 2}},
		{"SetFileAttributesTransactedW", "SetFileAttributesW", 3, {0, 1}},
		{"GetFullPathNameTransactedW", "GetFullPathNameW", 5, {0, 1, 2, 3}},
		{"GetLongPathNameTransactedW", "GetLongPathNameW", 4, {0, 1, 2}},
		{"FindFirstFileTransactedW", "FindFirstFileExW", 7, {0, 1, 2, 3, 4, 5}},
		{"FindFirstFileNameTransactedW", "FindFirstFileNameW", 5, {0, 1, 2, 3}},
		{"FindFirstStreamTransactedW", "FindFirstStreamW", 5, {0, 1, 2, 3}},
		{"CreateSymbolicLinkTransactedW", "CreateSymbolicLinkW", 4, {0, 1, 2}},
		{"CreateHardLinkTransactedW", "CreateHardLinkW", 4, {0, 1, 2}},
		{"CopyFileFromAppW", "CopyFileW", 3, {0, 1, 2}},
		{"CreateDirectoryFromAppW", "CreateDirectoryW", 2, {0, 1}},
		{"CreateFile2FromAppW", "CreateFile2", 5, {0, 1, 2, 3, 4}},
		{"CreateFileFromAppW", "CreateFileW", 7, {0, 1, 2, 3, 4, 5, 6}},
		{"DeleteFileFromAppW", "DeleteFileW", 1, {0}},
		{"FindFirstFileExFromAppW", "FindFirstFileExW", 6, {0, 1, 2, 3, 4, 5}},
		{"GetFileAttributesExFromAppW", "GetFileAttributesExW", 3, {0, 1, 2}},
		{"MoveFileFromAppW", "MoveFileW", 2, {0, 1}},
		{"RemoveDirectoryFromAppW", "RemoveDirectoryW", 1, {0}},
		{"ReplaceFileFromAppW", "ReplaceFileW", 6, {0, 1, 2, 3, 4, 5}},
		{"SetFileAttributesFromAppW", "SetFileAttributesW", 2, {0, 1}},
	};
	// A move that reports its progress is a move: a rename reports nothing on Windows either, and a copy across volumes is done at once.
	if (const auto plain = registry.find("MoveFileExW"))
		registry.add("MoveFileWithProgressW", 5, [handler = plain->second](ApiCall &call) {
			ApiCall inner(call.process, call.environment, {call[0], call[1], call[4]});
			handler(inner);
			call.ret(inner.result);
		});
	for (const auto &entry : transacted) {
		const auto plain = registry.find(entry.plain);
		if (!plain)
			continue;
		registry.add(entry.name, entry.arguments, [handler = plain->second, from = entry.from](ApiCall &call) {
			std::vector<uint64_t> words;
			for (const auto index : from)
				words.push_back(call[index]);
			ApiCall inner(call.process, call.environment, words);
			handler(inner);
			call.ret(inner.result);
		});
	}
}

}
