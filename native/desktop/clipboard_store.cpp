#include "clipboard_store.h"

#include "nt/host_names.h"
#include "nt/shared_file.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

// Each process that uses the clipboard holds a lock on the byte of its number in the state file, past everything the file will ever
// hold: the lock ends with the process, however it ends.
constexpr off_t presence = off_t(1) << 40;

std::filesystem::path clipboard_directory()
{
	const char *runtime = std::getenv("XDG_RUNTIME_DIR");
	const auto base = runtime && *runtime ? std::filesystem::path(runtime) : NativePrefix::from_environment().root();
	const auto directory = base / ("raven-clipboard-" + prefix_tag());
	std::error_code error;
	std::filesystem::create_directories(directory, error);
	std::filesystem::permissions(directory, std::filesystem::perms::owner_all, error);
	return directory;
}

std::filesystem::path bytes_path(uint64_t serial)
{
	return clipboard_directory() / ("data-" + std::to_string(serial));
}

struct StoreLock {
	int descriptor;
	StoreLock() : descriptor(lock_directory(clipboard_directory())) {}
	~StoreLock()
	{
		if (descriptor >= 0)
			::close(descriptor);
	}
	StoreLock(const StoreLock &) = delete;
	StoreLock &operator=(const StoreLock &) = delete;
};

// The state in the file: the fixed fields in their order, then the listeners and the formats, each list after its length.
template <typename Visit> void every_field(ClipboardState &state, Visit &&visit)
{
	visit(state.sequence);
	visit(state.told);
	visit(state.open);
	visit(state.open_process);
	visit(state.open_thread);
	visit(state.open_window);
	visit(state.owner_process);
	visit(state.owner);
	visit(state.viewer);
	visit(state.rendering);
	visit(state.last_serial);
	visit(state.host_sum);
}

class Writer {
public:
	std::vector<uint8_t> bytes;
	template <typename T> void operator()(const T &value)
	{
		const auto *from = reinterpret_cast<const uint8_t *>(&value);
		bytes.insert(bytes.end(), from, from + sizeof value);
	}
	template <typename T> void list(const std::vector<T> &values)
	{
		(*this)(uint32_t(values.size()));
		for (const auto &value : values)
			(*this)(value);
	}
};

class Reader {
public:
	explicit Reader(std::vector<uint8_t> bytes) : bytes(std::move(bytes)) {}
	template <typename T> void operator()(T &value)
	{
		if (bytes.size() - at < sizeof value) {
			at = bytes.size();
			return;
		}
		std::memcpy(&value, bytes.data() + at, sizeof value);
		at += sizeof value;
	}
	template <typename T> void list(std::vector<T> &values)
	{
		uint32_t count = 0;
		(*this)(count);
		values.resize(std::min<size_t>(count, (bytes.size() - at) / sizeof(T)));
		for (auto &value : values)
			(*this)(value);
	}

private:
	std::vector<uint8_t> bytes;
	size_t at = 0;
};

std::vector<uint8_t> read_all(int file)
{
	struct stat status{};
	if (::fstat(file, &status) != 0 || status.st_size <= 0)
		return {};
	std::vector<uint8_t> bytes(size_t(status.st_size));
	size_t done = 0;
	while (done < bytes.size()) {
		const auto count = ::pread(file, bytes.data() + done, bytes.size() - done, off_t(done));
		if (count < 0 && errno == EINTR)
			continue;
		if (count <= 0)
			break;
		done += size_t(count);
	}
	bytes.resize(done);
	return bytes;
}

bool write_all(int file, std::span<const uint8_t> bytes)
{
	size_t done = 0;
	while (done < bytes.size()) {
		const auto count = ::pwrite(file, bytes.data() + done, bytes.size() - done, off_t(done));
		if (count < 0 && errno == EINTR)
			continue;
		if (count <= 0)
			return false;
		done += size_t(count);
	}
	return ::ftruncate(file, off_t(bytes.size())) == 0;
}

}

ClipboardFormat *ClipboardState::find(uint32_t format)
{
	const auto found = std::find_if(formats.begin(), formats.end(), [&](const auto &entry) { return entry.format == format; });
	return found == formats.end() ? nullptr : &*found;
}

void ClipboardState::drop_promises()
{
	// A format made from a promise is a promise too; the bytes already made from one that was kept stay.
	std::vector<uint32_t> gone;
	for (const auto &entry : formats)
		if (!entry.from && !entry.serial)
			gone.push_back(entry.format);
	std::erase_if(formats, [&](const auto &entry) {
		return !entry.serial && std::find(gone.begin(), gone.end(), entry.from ? entry.from : entry.format) != gone.end();
	});
}

ClipboardStore::~ClipboardStore()
{
	if (file < 0)
		return;
	const StoreLock guard;
	// The last process of the prefix takes the clipboard with it: what was copied is nobody's to read later.
	if (::flock(file, LOCK_EX | LOCK_NB) == 0) {
		std::error_code error;
		for (const auto &entry : std::filesystem::directory_iterator(clipboard_directory(), error))
			if (entry.path().filename().string().starts_with("data-"))
				std::filesystem::remove(entry.path(), error);
		(void)!::ftruncate(file, 0);
	}
	::close(file);
}

void ClipboardStore::open()
{
	if (std::exchange(opened, true))
		return;
	const StoreLock guard;
	const auto directory = clipboard_directory();
	file = ::open((directory / "state").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (file < 0)
		return;
	// Every process of the prefix keeps the file locked while it lives: one that gets it alone finds what a session that ended left.
	if (::flock(file, LOCK_EX | LOCK_NB) == 0) {
		(void)!::ftruncate(file, 0);
		std::error_code error;
		for (const auto &entry : std::filesystem::directory_iterator(directory, error))
			if (entry.path().filename().string().starts_with("data-"))
				std::filesystem::remove(entry.path(), error);
	}
	while (::flock(file, LOCK_SH) != 0 && errno == EINTR) {}
	struct flock mine{};
	mine.l_type = F_WRLCK;
	mine.l_whence = SEEK_SET;
	mine.l_start = presence + ::getpid();
	mine.l_len = 1;
	(void)::fcntl(file, F_OFD_SETLK, &mine);
}

bool ClipboardStore::living(uint32_t process) const
{
	if (process == uint32_t(::getpid()))
		return true;
	struct flock theirs{};
	theirs.l_type = F_WRLCK;
	theirs.l_whence = SEEK_SET;
	theirs.l_start = presence + off_t(process);
	theirs.l_len = 1;
	return ::fcntl(file, F_OFD_GETLK, &theirs) != 0 || theirs.l_type != F_UNLCK;
}

bool ClipboardStore::clean(ClipboardState &state) const
{
	bool changed = false;
	if (state.open && !living(state.open_process)) {
		state.open = false;
		state.open_window = 0;
		changed = true;
	}
	if (state.rendering && !living(state.rendering)) {
		state.rendering = 0;
		changed = true;
	}
	if (state.owner && state.owner_process && !living(state.owner_process)) {
		const size_t before = state.formats.size();
		state.drop_promises();
		state.owner = 0;
		if (state.formats.size() != before)
			++state.sequence;
		changed = true;
	}
	return changed;
}

void ClipboardStore::discard(const ClipboardState &before, const ClipboardState &after)
{
	for (const auto &entry : before.formats) {
		if (!entry.serial || std::any_of(after.formats.begin(), after.formats.end(), [&](const auto &other) { return other.serial == entry.serial; }))
			continue;
		if (file < 0)
			std::erase_if(own_bytes, [&](const auto &kept) { return kept.first == entry.serial; });
		else
			::unlink(bytes_path(entry.serial).c_str());
	}
}

void ClipboardStore::with(const std::function<bool(ClipboardState &)> &use)
{
	const std::lock_guard held(lock);
	open();
	if (file < 0) {
		const auto before = own;
		use(own);
		discard(before, own);
		return;
	}
	const StoreLock guard;
	ClipboardState state;
	if (auto bytes = read_all(file); !bytes.empty()) {
		Reader reader(std::move(bytes));
		every_field(state, reader);
		reader.list(state.listeners);
		reader.list(state.formats);
	}
	const auto before = state;
	const bool cleaned = clean(state);
	if (!use(state) && !cleaned)
		return;
	Writer writer;
	every_field(state, writer);
	writer.list(state.listeners);
	writer.list(state.formats);
	if (write_all(file, writer.bytes))
		discard(before, state);
}

ClipboardState ClipboardStore::look()
{
	ClipboardState copy;
	with([&](ClipboardState &state) {
		copy = state;
		return false;
	});
	return copy;
}

uint64_t ClipboardStore::keep(ClipboardState &state, std::span<const uint8_t> bytes)
{
	const uint64_t serial = state.last_serial + 1;
	if (file < 0) {
		own_bytes.emplace_back(serial, std::vector<uint8_t>(bytes.begin(), bytes.end()));
	} else {
		const auto path = bytes_path(serial);
		const int target = ::open(path.c_str(), O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
		if (target < 0)
			return 0;
		const bool written = write_all(target, bytes);
		::close(target);
		if (!written) {
			::unlink(path.c_str());
			return 0;
		}
	}
	state.last_serial = serial;
	return serial;
}

std::optional<std::vector<uint8_t>> ClipboardStore::bytes(uint64_t serial)
{
	if (file < 0) {
		for (const auto &kept : own_bytes)
			if (kept.first == serial)
				return kept.second;
		return std::nullopt;
	}
	const int source = ::open(bytes_path(serial).c_str(), O_RDONLY | O_CLOEXEC);
	if (source < 0)
		return std::nullopt;
	auto bytes = read_all(source);
	::close(source);
	return bytes;
}

}
