#include "paths.h"
#include "actctx.h"
#include "apps.h"
#include "confine.h"
#include "file_attributes.h"
#include "file_security.h"
#include "msix.h"
#include "sandbox.h"
#include "text.h"
#include "system_exports.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <linux/openat2.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace raven {

namespace {

// Whether a file is a library with code of the other width. One of managed code alone serves programs of both.
bool has_other_width(const std::filesystem::path &file, bool wide)
{
	std::ifstream in(file, std::ios::binary);
	std::array<uint8_t, 0x100> header{};
	const auto word = [&header](size_t at) { return uint32_t(header[at] | header[at + 1] << 8); };
	if (!in.read(reinterpret_cast<char *>(header.data()), 0x40) || word(0) != 0x5a4d)
		return false;
	const uint32_t place = word(0x3c) | word(0x3e) << 16;
	in.seekg(place);
	in.read(reinterpret_cast<char *>(header.data()), std::streamsize(header.size()));
	if (in.gcount() < 0x100 || word(0) != 0x4550 || word(2))
		return false;
	const uint32_t magic = word(24);
	const bool is_64 = magic == 0x20b;
	if ((!is_64 && magic != 0x10b) || is_64 == wide)
		return false;
	// The directory of the managed header, the fifteenth.
	const size_t managed = 24 + (is_64 ? 112 : 96) + 14 * 8;
	return !word(managed) && !word(managed + 2);
}

constexpr std::u16string_view volume_prefix = u"\\\\?\\Volume{52415645-0000-0000-0000-0000000000";

std::u16string strip_namespace(std::u16string_view path)
{
	// A volume's name stands for its drive: two hex digits of the letter, then the brace that closes the GUID.
	if (path.size() >= volume_prefix.size() + 3 && equal_fold(path.substr(0, volume_prefix.size()), volume_prefix) && path[volume_prefix.size() + 2] == u'}') {
		const auto digit = [](char16_t c) { return c >= u'0' && c <= u'9' ? c - u'0' : (c | 0x20) >= u'a' && (c | 0x20) <= u'f' ? (c | 0x20) - u'a' + 10 : -1; };
		const int high = digit(path[volume_prefix.size()]), low = digit(path[volume_prefix.size() + 1]);
		if (high >= 0 && low >= 0 && high * 16 + low >= u'A' && high * 16 + low <= u'Z')
			return std::u16string{char16_t(high * 16 + low), u':'} + std::u16string(path.substr(volume_prefix.size() + 3));
	}
	for (const std::u16string_view prefix : {u"\\\\?\\", u"\\\\.\\", u"\\??\\"})
		if (path.starts_with(prefix) && path.size() > prefix.size() + 1 && path[prefix.size() + 1] == u':')
			return std::u16string(path.substr(prefix.size()));
	return std::u16string(path);
}

// How many times a lookup looked at a folder itself, told at the end with RAVEN_TRACE_PATHS.
struct FolderChecks {
	std::atomic<uint64_t> count{0};
	~FolderChecks()
	{
		if (std::getenv("RAVEN_TRACE_PATHS"))
			std::fprintf(stderr, "paths: folders checked %llu times\n", (unsigned long long)count.load());
	}
};
FolderChecks folder_checks;

// Looks for an entry that differs from name only by case, so Windows spellings find Linux files. The entries of a folder are kept by
// their upper-case spelling: programs ask for files that are not there by the hundred, Office for a library at each click, and each miss
// read the whole folder. A folder kept is watched with inotify, whose events the kernel queues as each change is made, so the queue
// read before each lookup tells what each listing gained and lost, and a lookup in a folder that is watched looks at nothing on disk.
// Without a watch (none left, or no inotify) a folder is checked by its time stamp at each lookup, and one changed in the last two
// seconds is read again each time, as its time stamp may not have moved for a change made within the same tick. The later names of one path
// do not `look` at the queue again: the first did. `folder` tells that the entry is known to be a folder itself, and no link to one.
std::optional<std::string> case_match(const std::filesystem::path &directory, const std::string &name, bool look = true, bool *folder = nullptr)
{
	const auto key = [](std::u16string text) {
		for (auto &character : text)
			character = upper_case(character);
		return text;
	};
	struct Listing {
		timespec changed{};
		int watch = -1;
		// With each name, whether it is known to be a folder.
		std::unordered_map<std::string, bool> exact;
		// Names that differ only by case stand side by side, so one deleted leaves the others.
		std::unordered_multimap<std::u16string, std::string> names;
		void add(std::u16string folded, const char *name, bool folder)
		{
			if (exact.insert_or_assign(name, folder).second)
				names.emplace(std::move(folded), name);
		}
		void remove(const std::u16string &folded, const char *name)
		{
			if (!exact.erase(name))
				return;
			for (auto [at, end] = names.equal_range(folded); at != end; ++at)
				if (at->second == name) {
					names.erase(at);
					break;
				}
		}
	};
	struct Listings {
		std::mutex lock;
		std::unordered_map<std::string, Listing> folders;
		// The folders each watch stands for: the kernel gives a folder one watch however it is spelled, so two spellings of it share one.
		std::unordered_map<int, std::vector<std::string>> watched;
		int notify = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		// A child the runtime forks without a new program, as a warm host forks each start, would read the parent's queue of events:
		// what one of them read the other would never see, and a listing the other kept would stay as it was. The child starts over.
		void start_over()
		{
			if (notify >= 0)
				::close(notify);
			notify = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
			folders.clear();
			watched.clear();
		}
		void forget(const std::string &folder)
		{
			const auto found = folders.find(folder);
			if (found == folders.end())
				return;
			const int watch = found->second.watch;
			folders.erase(found);
			if (watch < 0)
				return;
			auto &spellings = watched[watch];
			std::erase(spellings, folder);
			if (spellings.empty()) {
				::inotify_rm_watch(notify, watch);
				watched.erase(watch);
			}
		}
		// Brings the listings up to what happened in their folders since the last lookup, and drops those of folders deleted or moved.
		void drain(std::u16string (*key)(std::u16string))
		{
			alignas(inotify_event) char events[4096];
			for (ssize_t length; notify >= 0 && (length = ::read(notify, events, sizeof events)) > 0;)
				for (ssize_t at = 0; at < length;) {
					const auto *event = reinterpret_cast<const inotify_event *>(events + at);
					at += ssize_t(sizeof(inotify_event) + event->len);
					if (event->mask & IN_Q_OVERFLOW) {
						while (!folders.empty())
							forget(folders.begin()->first);
						continue;
					}
					const auto found = watched.find(event->wd);
					if (found == watched.end())
						continue;
					const bool added = event->mask & (IN_CREATE | IN_MOVED_TO), removed = event->mask & (IN_DELETE | IN_MOVED_FROM);
					if (event->len && (added || removed)) {
						const auto folded = key(from_utf8(event->name));
						for (const auto &folder : found->second)
							if (const auto listing = folders.find(folder); listing != folders.end())
								added ? listing->second.add(folded, event->name, event->mask & IN_ISDIR) : listing->second.remove(folded, event->name);
						continue;
					}
					const auto spellings = found->second;
					for (const auto &folder : spellings)
						forget(folder);
				}
		}
	};
	// It lives as long as the host, past the end of main, as the host threads that look names up do.
	static auto *listings = new Listings;
	// The lock is held over the fork, so a child forked while another thread looks a name up does not start with it taken.
	[[maybe_unused]] static const bool forks_handled = ::pthread_atfork([] { listings->lock.lock(); }, [] { listings->lock.unlock(); }, [] {
		listings->start_over();
		listings->lock.unlock();
	}) == 0;
	std::lock_guard guard(listings->lock);
	if (look)
		listings->drain(key);
	auto cached = listings->folders.find(directory.native());
	if (cached == listings->folders.end() || cached->second.watch < 0) {
		folder_checks.count.fetch_add(1, std::memory_order_relaxed);
		struct stat status{};
		if (::stat(directory.c_str(), &status) != 0)
			return std::nullopt;
		timespec now{};
		::clock_gettime(CLOCK_REALTIME, &now);
		const bool settled = now.tv_sec - status.st_mtim.tv_sec > 2;
		if (!settled || cached == listings->folders.end() || cached->second.changed.tv_sec != status.st_mtim.tv_sec ||
			cached->second.changed.tv_nsec != status.st_mtim.tv_nsec) {
			listings->forget(directory.native());
			if (listings->folders.size() > 4096)
				while (!listings->folders.empty())
					listings->forget(listings->folders.begin()->first);
			// Watched before it is read: a change made while it is read reaches the listing at the next lookup.
			Listing listing{status.st_mtim, -1, {}, {}};
			if (listings->notify >= 0)
				listing.watch = ::inotify_add_watch(listings->notify, directory.c_str(),
					IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR);
			DIR *handle = ::opendir(directory.c_str());
			if (!handle) {
				if (listing.watch >= 0 && !listings->watched.contains(listing.watch))
					::inotify_rm_watch(listings->notify, listing.watch);
				// A folder the sandbox lets the host pass through but not list: the name is looked at itself.
				std::error_code ignored;
				return std::filesystem::exists(directory / name, ignored) ? std::optional<std::string>(name) : std::nullopt;
			}
			while (const auto *entry = ::readdir(handle))
				listing.add(key(from_utf8(entry->d_name)), entry->d_name, entry->d_type == DT_DIR);
			::closedir(handle);
			if (listing.watch >= 0)
				listings->watched[listing.watch].push_back(directory.native());
			cached = listings->folders.insert_or_assign(directory.native(), std::move(listing)).first;
		}
	}
	if (const auto same = cached->second.exact.find(name); same != cached->second.exact.end()) {
		if (folder)
			*folder = same->second;
		return name;
	}
	const auto found = cached->second.names.find(key(from_utf8(name)));
	if (found == cached->second.names.end())
		return std::nullopt;
	if (folder)
		*folder = cached->second.exact.at(found->second);
	return found->second;
}
}

std::u16string NativePaths::volume_name(char16_t letter)
{
	constexpr char16_t hex[] = u"0123456789abcdef";
	return std::u16string(volume_prefix) + hex[(letter >> 4) & 15] + hex[letter & 15] + u"}\\";
}

std::vector<std::u16string> NativePaths::path_folders(std::u16string_view value)
{
	std::vector<std::u16string> folders;
	for (size_t at = 0; at <= value.size();) {
		const auto end = std::min(value.find(u';', at), value.size());
		auto folder = std::u16string(value.substr(at, end - at));
		if (folder.size() >= 2 && folder.front() == u'"' && folder.back() == u'"')
			folder = folder.substr(1, folder.size() - 2);
		if (!folder.empty())
			folders.push_back(std::move(folder));
		at = end + 1;
	}
	return folders;
}

std::optional<std::u16string> NativePaths::environment_value(std::u16string_view block, std::u16string_view name)
{
	for (size_t at = 0; at < block.size();) {
		const auto end = std::min(block.find(u'\0', at), block.size());
		const auto entry = block.substr(at, end - at);
		if (entry.empty())
			break;
		if (entry.size() > name.size() && entry[name.size()] == u'=' && equal_fold(entry.substr(0, name.size()), name))
			return std::u16string(entry.substr(name.size() + 1));
		at = end + 1;
	}
	return std::nullopt;
}

std::u16string NativePaths::volume_device(char16_t letter)
{
	const auto number = std::to_string((letter - u'A' + 24) % 26 + 1);
	return u"\\Device\\HarddiskVolume" + std::u16string(number.begin(), number.end());
}

std::u16string NativePaths::device_path(std::u16string_view dos)
{
	// A folder is named without a closing backslash, except the root of a volume.
	if (dos.size() > 3 && (dos.back() == u'\\' || dos.back() == u'/'))
		return device_path(dos.substr(0, dos.size() - 1));
	if (dos.starts_with(u"\\\\?\\") || dos.starts_with(u"\\\\.\\"))
		return dos.size() > 8 && equal_fold(dos.substr(4, 4), u"UNC\\") ? u"\\Device\\Mup" + std::u16string(dos.substr(7)) :
			device_path(dos.substr(4));
	if (dos.size() >= 2 && dos[1] == u':' && ((dos[0] | 0x20) >= u'a' && (dos[0] | 0x20) <= u'z'))
		return volume_device(char16_t(dos[0] & ~0x20)) + std::u16string(dos.substr(2));
	if (dos.size() > 2 && dos[0] == u'\\' && dos[1] == u'\\' && dos[2] != u'?' && dos[2] != u'.')
		return u"\\Device\\Mup" + std::u16string(dos.substr(1));
	return {};
}

uint32_t NativePaths::drives() const
{
	uint32_t mask = 0;
	for (char16_t letter = u'A'; letter <= u'Z'; ++letter) {
		const std::u16string root{letter, u':', u'\\'};
		if (const auto resolved = resolve(root); resolved && resolved->exists)
			mask |= 1u << (letter - u'A');
	}
	return mask;
}

NativePaths::NativePaths(const NativePrefix &prefix) : prefix(prefix), directory(u"C:\\")
{
	for (auto &folder : drive_folders)
		folder.store(-1, std::memory_order_relaxed);
}

NativePaths::~NativePaths()
{
	for (auto &folder : drive_folders)
		if (const int descriptor = folder.load(std::memory_order_relaxed); descriptor >= 0)
			::close(descriptor);
	if (const int descriptor = prefix_folder.load(std::memory_order_relaxed); descriptor >= 0)
		::close(descriptor);
}

int NativePaths::status(const std::filesystem::path &host, struct stat &result, bool follow) const
{
	const auto [folder, rest] = place(host);
	return ::fstatat(folder, rest, &result, follow ? 0 : AT_SYMLINK_NOFOLLOW);
}

std::pair<int, const char *> NativePaths::place(const std::filesystem::path &host) const
{
	// PREFIX/drive_X/rest: the letter X and the rest, which is read from the drive's folder.
	const auto &text = host.native(), &root = prefix.root().native();
	const size_t letter_at = root.size() + 7;
	if (text.size() > letter_at + 1 && text.compare(0, root.size(), root) == 0 && text.compare(root.size(), 7, "/drive_") == 0 &&
		text[letter_at] >= 'c' && text[letter_at] <= 'y' && text[letter_at + 1] == '/') {
		auto &folder = drive_folders[size_t(text[letter_at] - 'c')];
		int descriptor = folder.load(std::memory_order_acquire);
		if (descriptor < 0) {
			const int opened = ::open(text.substr(0, letter_at + 1).c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
			if (opened >= 0) {
				// Two threads may open it at once: the first one stored is kept.
				if (folder.compare_exchange_strong(descriptor, opened, std::memory_order_acq_rel))
					descriptor = opened;
				else
					::close(opened);
			}
		}
		if (descriptor >= 0) {
			const char *rest = text.c_str() + letter_at + 2;
			return {descriptor, *rest ? rest : "."};
		}
	}
	return {AT_FDCWD, text.c_str()};
}

std::optional<std::filesystem::path> NativePaths::drive_root(char16_t letter) const
{
	if (letter >= u'A' && letter <= u'Z')
		letter = char16_t(letter + 32);
	if (letter < u'a' || letter > u'z')
		return std::nullopt;
	if (letter == u'z') {
		if (!sandbox().trusted() && sandbox().grants().empty())
			return std::nullopt;
		return std::filesystem::path("/");
	}
	auto root = prefix.root() / (std::string("drive_") + char(letter));
	std::error_code ignored;
	if (letter != u'c' && !std::filesystem::is_directory(root, ignored))
		return std::nullopt;
	return root;
}

bool NativePaths::device(std::u16string_view path)
{
	auto name = strip_namespace(path);
	if (name.starts_with(u"\\\\.\\"))
		name.erase(0, 4);
	const auto slash = name.find_last_of(u"\\/");
	if (slash != name.npos)
		return false;
	const auto dot = name.find(u'.');
	if (dot != name.npos)
		name.erase(dot);
	for (const std::u16string_view candidate : {u"NUL", u"CON", u"PRN", u"AUX", u"CONIN$", u"CONOUT$"})
		if (equal_fold(name, candidate))
			return true;
	if (name.size() == 4 && (equal_fold(name.substr(0, 3), u"COM") || equal_fold(name.substr(0, 3), u"LPT")) && name[3] >= u'1' && name[3] <= u'9')
		return true;
	return false;
}

std::u16string NativePaths::full(std::u16string_view input) const
{
	auto text = strip_namespace(input);
	if (text.empty())
		return {};
	for (auto &character : text)
		if (character == u'/')
			character = u'\\';
	std::u16string base;
	std::u16string_view rest = text;
	if (text.size() >= 2 && text[1] == u':') {
		const char16_t letter = upper_case(text[0]);
		if (letter < u'A' || letter > u'Z')
			return {};
		rest = rest.substr(2);
		if (rest.starts_with(u"\\"))
			base = std::u16string(1, letter) + u":";
		else if (const auto here = current(); upper_case(here[0]) == letter)
			base = here;
		else
			base = std::u16string(1, letter) + u":\\";
	} else if (text.starts_with(u"\\\\")) {
		return {};
	} else if (text.starts_with(u"\\")) {
		base = current().substr(0, 2);
	} else {
		base = current();
	}
	// base is "X:" (rooted rest), "X:\" or "X:\dir..." (relative rest).
	std::vector<std::u16string> parts;
	const auto split = [&](std::u16string_view value) {
		for (size_t start = 0; start <= value.size();) {
			const auto end = value.find(u'\\', start);
			const auto part = value.substr(start, end == value.npos ? value.npos : end - start);
			if (part == u"..") {
				if (!parts.empty())
					parts.pop_back();
			} else if (!part.empty() && part != u".") {
				parts.emplace_back(part);
			}
			if (end == value.npos)
				break;
			start = end + 1;
		}
	};
	split(base.substr(base.size() > 2 ? 3 : base.size()));
	split(rest);
	std::u16string result = base.substr(0, 2);
	result[0] = upper_case(result[0]);
	for (const auto &part : parts)
		result += u"\\" + part;
	if (parts.empty() || (!rest.empty() && rest.back() == u'\\' && !parts.empty()))
		result += u"\\";
	return result;
}

std::u16string NativePaths::redirected(std::u16string path) const
{
	if (!wow64 || !redirecting)
		return path;
	const auto lower = [](std::u16string_view text) {
		std::u16string result(text);
		for (auto &character : result)
			if (character >= u'A' && character <= u'Z')
				character = char16_t(character + (u'a' - u'A'));
		return result;
	};
	const auto under = [&](std::u16string_view folder) {
		return path.size() >= folder.size() && lower(std::u16string_view(path).substr(0, folder.size())) == folder &&
			(path.size() == folder.size() || path[folder.size()] == u'\\');
	};
	if (under(u"c:\\windows\\sysnative"))
		return u"C:\\Windows\\System32" + path.substr(20);
	if (!under(u"c:\\windows\\system32"))
		return path;
	// The folders Windows leaves shared between the two widths.
	for (const auto folder : {u"c:\\windows\\system32\\catroot", u"c:\\windows\\system32\\catroot2", u"c:\\windows\\system32\\driverstore",
			u"c:\\windows\\system32\\drivers\\etc", u"c:\\windows\\system32\\logfiles", u"c:\\windows\\system32\\spool"})
		if (under(folder))
			return path;
	return u"C:\\Windows\\SysWOW64" + path.substr(19);
}

std::optional<NativePaths::Resolved> NativePaths::resolve(std::u16string_view input) const
{
	const auto path = redirected(full(input));
	auto result = resolve_direct(path);
	if (result && !result->exists && package_roots)
		if (auto virtual_file = resolve_virtual(path))
			return virtual_file;
	return result;
}

// The folders a package's vfs folder stands for, by the tokens App-V names them with; the longer folder comes first so that Common
// Files is not taken for a program folder.
std::optional<NativePaths::Resolved> NativePaths::resolve_virtual(const std::u16string &path) const
{
	static constexpr std::pair<std::u16string_view, std::u16string_view> tokens[] = {
		{u"C:\\Program Files (x86)\\Common Files", u"ProgramFilesCommonX86"}, {u"C:\\Program Files\\Common Files", u"ProgramFilesCommonX64"},
		{u"C:\\Program Files (x86)", u"ProgramFilesX86"}, {u"C:\\Program Files", u"ProgramFilesX64"}, {u"C:\\Windows\\SysWOW64", u"SystemX86"},
		{u"C:\\Windows\\System32", u"SystemX64"}, {u"C:\\Windows\\Fonts", u"Fonts"}, {u"C:\\Windows", u"Windows"},
		{u"C:\\ProgramData", u"Common AppData"}};
	for (const auto &[folder, token] : tokens) {
		if (path.size() <= folder.size() || path[folder.size()] != u'\\' || !equal_fold(std::u16string_view(path).substr(0, folder.size()), folder))
			continue;
		for (const auto &root : package_roots()) {
			const auto candidate = full(root + u"\\Root\\VFS\\" + std::u16string(token) + path.substr(folder.size()));
			// Looked up directly: a package's files never stand for files of another package.
			if (auto found = resolve_direct(candidate); found && found->exists)
				return found;
		}
		return std::nullopt;
	}
	return std::nullopt;
}

std::optional<NativePaths::Resolved> NativePaths::resolve_direct(const std::u16string &path) const
{
	if (path.size() < 3)
		return std::nullopt;
	const bool packaged = path.size() >= windows_apps.size() &&
		equal_fold(std::u16string_view(path).substr(0, windows_apps.size()), windows_apps) &&
		(path.size() == windows_apps.size() || path[windows_apps.size()] == u'\\');
	auto host = packaged ? std::optional(msix_store(prefix)) : drive_root(path[0]);
	if (!host)
		return std::nullopt;
	Resolved result{*host, true, true};
	std::u16string_view rest = std::u16string_view(path).substr(packaged ? windows_apps.size() : 3);
	if (packaged) {
		std::error_code error;
		result.exists = std::filesystem::is_directory(*host, error);
		result.writable = false;
	}
	const bool layered = !packaged && (path[0] | 0x20) != u'z' && app_layer().active();
	// Whether no folder above the path is a link, the drive's own among them: `folder` tells it of the last part, `straight` of those above.
	bool first = true, straight = true, folder = false;
	if (layered)
		case_match(prefix.root(), host->filename().string(), std::exchange(first, false), &folder);
	while (!rest.empty()) {
		const auto end = rest.find(u'\\');
		const auto part = rest.substr(0, end);
		if (!part.empty()) {
			const auto name = to_utf8(part);
			const bool last = end == rest.npos || end + 1 == rest.size();
			straight = straight && folder;
			folder = false;
			if (const auto match = result.exists ? case_match(result.host, name, std::exchange(first, false), &folder) : std::nullopt)
				result.host /= *match;
			else {
				// What is not there is no link.
				folder = true;
				result.host /= name;
				if (result.exists)
					result.exists = false;
				else
					result.parent_exists = false;
				if (!last)
					result.parent_exists = false;
			}
		}
		if (end == rest.npos)
			break;
		rest = rest.substr(end + 1);
	}
	if (layered)
		apply_layer(result, false, straight);
	if ((path[0] | 0x20) == u'z') {
		const auto access = sandbox().access(result.host);
		if (access == Sandbox::Access::none) {
			sandbox().refuse(result.host, "open");
			return Resolved{std::filesystem::path("/proc/raven-denied") / result.host.filename(), false, false, true, false};
		}
		result.writable = access == Sandbox::Access::write && !in_package_store(result.host);
	}
	return result;
}

bool NativePaths::listed(const std::filesystem::path &host) const
{
	bool in_layer = false;
	if (const auto relative = layer_relative(host, in_layer); !relative.empty() && !in_layer && app_layer().deleted(relative))
		return false;
	return in_prefix(host) || sandbox().access(host) != Sandbox::Access::none;
}

bool NativePaths::in_package_store(const std::filesystem::path &host) const
{
	const std::string_view path = host.native(), root = prefix.root().native();
	if (path.size() > root.size() && path.starts_with(root) && path[root.size()] == '/') {
		const auto relative = path.substr(root.size() + 1);
		const auto first = relative.substr(0, relative.find('/'));
		return first == "msix-packages" || first == "msix-trusted-publishers";
	}
	return false;
}

bool NativePaths::changeable(const std::filesystem::path &host) const
{
	if (in_package_store(host))
		return false;
	return in_prefix(host) || sandbox().access(host) == Sandbox::Access::write;
}

std::optional<std::filesystem::path> NativePaths::real_folder(const std::filesystem::path &folder) const
{
	std::error_code error;
	// A folder held open (/proc/self/fd/N) is read once, as its descriptor names it: looked up again by that name, it could be another.
	const auto real = folder.native().starts_with("/proc/self/fd/") ? std::filesystem::read_symlink(folder, error) :
		std::filesystem::weakly_canonical(folder, error);
	if (error)
		return std::nullopt;
	for (const auto &root : {prefix.root(), app_layer().active() ? layer_root() : std::filesystem::path()}) {
		if (root.empty())
			continue;
		const auto inside = real.lexically_relative(std::filesystem::weakly_canonical(root, error));
		if (!error && !inside.empty() && *inside.begin() != "..")
			return inside == "." ? root : root / inside;
	}
	return std::nullopt;
}

bool NativePaths::in_drives(const std::filesystem::path &host) const
{
	for (const auto &root : {prefix.root(), app_layer().active() ? layer_root() : std::filesystem::path()}) {
		const auto inside = root.empty() ? std::filesystem::path() : host.lexically_normal().lexically_relative(root);
		if (const auto drive = inside.empty() ? std::string() : inside.begin()->string(); drive.size() == 7 && drive.starts_with("drive_"))
			return true;
	}
	return false;
}

bool NativePaths::in_prefix(const std::filesystem::path &host) const
{
	const auto within = [&](const std::string &root) {
		const auto &text = host.native();
		return text.size() > root.size() && text.compare(0, root.size(), root) == 0 && text[root.size()] == '/';
	};
	return within(prefix.root().native()) || (app_layer().active() && within(layer_root().native()));
}

bool NativePaths::shared(const std::filesystem::path &host) const
{
	bool in_layer = false;
	const auto relative = layer_relative(host, in_layer);
	return relative.empty() ? in_prefix(host) : !in_layer && app_layer().owns(relative);
}

const std::filesystem::path &NativePaths::layer_root() const
{
	return app_layer().root();
}

std::string NativePaths::layer_relative(const std::filesystem::path &host, bool &in_layer) const
{
	const auto inside = [&](const std::filesystem::path &root) -> std::string {
		const auto &base = root.native();
		const auto &text = host.native();
		if (text.size() > base.size() && text.compare(0, base.size(), base) == 0 && text[base.size()] == '/')
			return text.substr(base.size() + 1);
		return {};
	};
	if (!app_layer().active())
		return {};
	if (auto relative = inside(layer_root()); !relative.empty()) {
		in_layer = true;
		return relative;
	}
	in_layer = false;
	return inside(prefix.root());
}

// A prefix path as an installed program sees it: its layer's copy stands over the prefix's, a path it deleted is missing, and what it
// makes where it does not own goes to the layer.
int NativePaths::root_folder() const
{
	int descriptor = prefix_folder.load(std::memory_order_acquire);
	if (descriptor < 0) {
		const int opened = ::open(prefix.root().c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
		// Two threads may open it at once: the first one stored is kept.
		if (opened >= 0 && prefix_folder.compare_exchange_strong(descriptor, opened, std::memory_order_acq_rel))
			return opened;
		if (opened >= 0)
			::close(opened);
	}
	return descriptor;
}

std::filesystem::path NativePaths::through_links(const std::filesystem::path &host, bool whole) const
{
	const auto folder = whole ? host : host.parent_path();
	// Nearly no folder is reached through a link: the kernel says so in one walk, where the library asks about each folder on the way.
	const auto &path = folder.native(), &root = prefix.root().native();
	if (path.size() > root.size() + 1 && path.starts_with(root) && path[root.size()] == '/') {
		const int top = root_folder();
		open_how how{};
		how.flags = O_PATH | O_CLOEXEC;
		how.resolve = RESOLVE_NO_SYMLINKS | RESOLVE_BENEATH;
		const int opened = top < 0 ? -1 : int(::syscall(SYS_openat2, top, path.c_str() + root.size() + 1, &how, sizeof how));
		if (opened >= 0) {
			::close(opened);
			return host;
		}
	}
	std::error_code error;
	const auto real = std::filesystem::weakly_canonical(folder, error);
	if (error || real == folder)
		return host;
	auto inside = real.lexically_relative(prefix.root());
	if (inside.empty() || *inside.begin() == "..")
		inside = real.lexically_relative(std::filesystem::weakly_canonical(prefix.root(), error));
	if (error || inside.empty() || *inside.begin() == "..")
		return host;
	const auto target = inside == "." ? prefix.root() : prefix.root() / inside;
	return whole ? target : target / host.filename();
}

void NativePaths::apply_layer(Resolved &result, bool followed, bool straight) const
{
	bool in_layer = false;
	const auto relative = layer_relative(result.host, in_layer);
	if (relative.empty() || in_layer)
		return;
	const auto &layer = app_layer();
	// The layer is walked by the prefix's spelling, each name matched without case like the prefix's own.
	auto copy = layer_root();
	// The folder of the layers is watched as every folder looked in, so a program without a layer yet costs no look at the disk.
	const auto layers = copy.parent_path();
	const auto id = copy.filename().string();
	bool folder = false;
	bool found = case_match(layers, id, false, &folder) == id && (folder || std::filesystem::is_directory(copy)), parent_found = found;
	const bool deletions = case_match(layers, id + ".deleted", false).has_value();
	const std::filesystem::path parts(relative);
	for (const auto &part : parts) {
		parent_found = found;
		const auto match = found ? case_match(copy, part.string()) : std::nullopt;
		copy /= match ? *match : part.string();
		found = match.has_value();
	}
	if (found) {
		result.host = copy;
		result.exists = result.parent_exists = true;
		return;
	}
	const bool hidden = deletions && layer.deleted(relative), prefix_parent = result.parent_exists;
	// A path through a link to a folder of the prefix, where the layer holds none of its own, is the path of what the link points to, as
	// Windows follows it: a change made through the link lands in the layer where the file really is, and the link stays a link.
	if (!followed && !straight && !parent_found && !hidden)
		if (const auto real = through_links(result.host); real != result.host) {
			result.host = real;
			apply_layer(result, true);
			return;
		}
	if (hidden)
		result.exists = false;
	if (!result.exists) {
		const auto parent = std::filesystem::path(relative).parent_path().generic_string();
		if (!parent.empty() && deletions && layer.deleted(parent))
			result.parent_exists = false;
		else if (parent_found)
			result.parent_exists = true;
		// A new name goes where its folder is: into the prefix, where the program makes it its own, unless only its layer holds the
		// folder; a name it deleted from the prefix comes back in its layer.
		if (!layer.owns(relative) && (hidden || !prefix_parent))
			result.host = copy;
	}
}

std::filesystem::path NativePaths::preferred(const std::filesystem::path &host) const
{
	bool in_layer = false;
	const auto relative = layer_relative(host, in_layer);
	if (relative.empty() || in_layer)
		return host;
	std::error_code error;
	const auto copy = layer_root() / relative;
	return std::filesystem::exists(std::filesystem::symlink_status(copy, error)) ? copy : host;
}

std::optional<std::vector<NativePaths::Entry>> NativePaths::entries(const std::filesystem::path &directory, DIR *listing,
	const std::function<bool(std::u16string_view)> &wanted) const
{
	bool in_layer = false;
	auto relative = layer_relative(directory, in_layer);
	// Through a link of the prefix, the layer's entries are those of the folder it points to.
	if (!relative.empty() && !in_layer)
		if (const auto real = through_links(directory, true); real != directory)
			if (auto followed = layer_relative(real, in_layer); !followed.empty())
				relative = std::move(followed);
	// The other side is read once, whole: looking there for each name costs more than the names do.
	std::unordered_set<std::string> others;
	const auto other = relative.empty() ? std::filesystem::path() : in_layer ? prefix.root() / relative : layer_root() / relative;
	if (!other.empty()) {
		const std::unique_ptr<DIR, int (*)(DIR *)> stream(::opendir(other.c_str()), ::closedir);
		while (const auto *item = stream ? ::readdir(stream.get()) : nullptr)
			if (const std::string_view name = item->d_name; name != "." && name != "..")
				others.emplace(name);
	}
	// Everything in a folder of the layer shows, and all of the prefix to a program that deleted nothing there.
	const bool all = in_layer || (in_prefix(directory / ".") && !app_layer().any_deleted());
	std::vector<Entry> found;
	for (;;) {
		errno = 0;
		const auto *item = ::readdir(listing);
		if (!item) {
			if (errno)
				return std::nullopt;
			break;
		}
		const bool both = !others.empty() && others.erase(item->d_name);
		auto name = from_utf8(item->d_name);
		if (!wanted(name))
			continue;
		auto host = directory / item->d_name;
		if (all || listed(host))
			found.push_back({std::move(name), both && !in_layer ? other / item->d_name : std::move(host)});
	}
	for (const auto &left : others) {
		// A prefix entry the program deleted stays hidden; a layer entry always shows.
		if (in_layer && app_layer().deleted(relative + "/" + left))
			continue;
		if (auto name = from_utf8(left); wanted(name))
			found.push_back({std::move(name), other / left});
	}
	return found;
}

bool NativePaths::prepare_change(Resolved &resolved, bool copy, bool tree) const
{
	bool in_layer = false;
	const auto relative = layer_relative(resolved.host, in_layer);
	if (relative.empty())
		return true;
	const auto &layer = app_layer();
	if (!in_layer && layer.owns(relative))
		return true;
	// Nothing in the prefix by that name: what the program makes there is its own, and every program sees it.
	std::error_code missing;
	if (!in_layer && !std::filesystem::exists(std::filesystem::symlink_status(resolved.host, missing))) {
		layer.claim(relative);
		return true;
	}
	const auto target = in_layer ? resolved.host : layer_root() / relative;
	std::error_code error;
	// The folders above it, as the prefix spells them.
	auto folder = layer_root();
	std::filesystem::create_directories(folder, error);
	const auto parent = std::filesystem::path(relative).parent_path();
	for (const auto &part : parent) {
		const auto match = case_match(folder, part.string());
		folder /= match ? *match : part.string();
		if (!match && !std::filesystem::create_directory(folder, error) && error)
			return false;
	}
	if (!in_layer && copy && resolved.exists) {
		const auto status = std::filesystem::symlink_status(resolved.host, error);
		if (std::filesystem::is_directory(status) && tree)
			std::filesystem::copy(resolved.host, target, std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks |
				std::filesystem::copy_options::skip_existing, error);
		else if (std::filesystem::is_directory(status))
			std::filesystem::create_directory(target, error);
		else if (std::filesystem::is_symlink(status)) {
			// A relative link keeps pointing where it did in the prefix, from the folders the host really finds. The copy's folder is held
			// from the check to the link, as the link functions hold theirs.
			auto content = std::filesystem::read_symlink(resolved.host, error);
			const int held = ::open(target.parent_path().c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
			if (!error && content.is_relative()) {
				const auto from = real_folder(resolved.host.parent_path());
				const auto to = held < 0 ? std::nullopt : real_folder("/proc/self/fd/" + std::to_string(held));
				const auto place = from ? (*from / content).lexically_normal() : std::filesystem::path();
				content = to && in_drives(place) ? place.lexically_relative(*to) : std::filesystem::path();
			}
			const bool made = !error && held >= 0 && !content.empty() && !::symlinkat(content.c_str(), held, target.filename().c_str());
			if (held >= 0)
				::close(held);
			if (!made)
				return false;
		}
		else {
			std::error_code ignored;
			const bool made = !std::filesystem::exists(std::filesystem::symlink_status(target, ignored));
			std::filesystem::copy_file(resolved.host, target, std::filesystem::copy_options::overwrite_existing, error);
			if (!error)
				std::filesystem::last_write_time(target, std::filesystem::last_write_time(resolved.host, error), error);
			// An incomplete copy would hide the shared file from the program from then on; one that another runtime of the program made
			// meanwhile stays.
			if (error && made)
				std::filesystem::remove(target, ignored);
		}
		if (error)
			return false;
		if (!std::filesystem::is_symlink(status))
			copy_file_security(resolved.host, target);
			copy_file_attributes(resolved.host, target);
	}
	if (layer.deleted(relative))
		layer.mark_deleted(relative, false);
	resolved.host = target;
	resolved.parent_exists = true;
	return true;
}

bool NativePaths::remove_tree(const std::filesystem::path &host) const
{
	std::error_code error;
	bool in_layer = false;
	const auto relative = layer_relative(host, in_layer);
	if (relative.empty() || (!in_layer && app_layer().owns(relative))) {
		std::filesystem::remove_all(host, error);
		return !error;
	}
	std::filesystem::remove_all(layer_root() / relative, error);
	if (std::filesystem::exists(std::filesystem::symlink_status(prefix.root() / relative, error)))
		app_layer().mark_deleted(relative, true);
	return true;
}

std::optional<NativePaths::Resolved> NativePaths::resolve_change(std::u16string_view path, bool copy, bool tree) const
{
	auto resolved = resolve(path);
	if (!resolved)
		return std::nullopt;
	if (resolved->denied || !resolved->writable) {
		if (!resolved->denied)
			sandbox().refuse(resolved->host, "change");
		return std::nullopt;
	}
	if (!prepare_change(*resolved, copy, tree))
		return std::nullopt;
	return resolved;
}

int NativePaths::remove(const std::filesystem::path &host, bool directory) const
{
	// A link to a folder goes as a folder does, and only the link goes: what it points to is neither looked at nor touched.
	const auto link = [](const std::filesystem::path &path) {
		std::error_code error;
		return std::filesystem::is_symlink(std::filesystem::symlink_status(path, error));
	};
	const auto plain = [&] { return host_remove(host, directory && !link(host)) ? errno : 0; };
	bool in_layer = false;
	const auto relative = layer_relative(host, in_layer);
	if (relative.empty())
		return plain();
	const auto &layer = app_layer();
	if (!in_layer && layer.owns(relative))
		return plain();
	const auto shared = prefix.root() / relative;
	std::error_code error;
	const bool in_shared = std::filesystem::exists(std::filesystem::symlink_status(shared, error)) && !layer.deleted(relative);
	if (!in_layer && !in_shared)
		return ENOENT;
	if (in_shared && !in_layer && std::filesystem::is_directory(shared, error) != directory)
		return directory ? ENOTDIR : EISDIR;
	if (directory && in_shared && !link(in_layer ? host : shared)) {
		// A folder that still shows a prefix entry is not empty.
		for (const auto &entry : std::filesystem::directory_iterator(shared, error))
			if (!layer.deleted(relative + "/" + entry.path().filename().string()))
				return ENOTEMPTY;
	}
	if (in_layer)
		if (const int failure = plain(); failure)
			return failure;
	if (in_shared)
		layer.mark_deleted(relative, true);
	return 0;
}

bool NativePaths::set_dll_directory(std::optional<std::u16string> path)
{
	if (path && !path->empty()) {
		*path = full(*path);
		if (path->empty()) return false;
	}
	dll_folder = std::move(path);
	return true;
}

std::optional<NativePaths::Resolved> NativePaths::find_library(std::u16string_view image_path, std::u16string_view name,
	bool wide, uint32_t flags) const
{
	// A full path names the file itself. A relative one, a folder and a file below it included, is looked for below each folder of the
	// search, as LoadLibraryEx appends the whole relative path to every one.
	if (name.find(u':') != name.npos || name.starts_with(u'\\') || name.starts_with(u'/'))
		return resolve(name);
	const auto program = full(image_path);
	const auto application = program.substr(0, program.find_last_of(u'\\'));
	uint32_t search = flags & 0x1f00;
	if (search & 0x1000) search |= 0xe00;
	std::vector<std::u16string> folders;
	if (!search || (search & 0x200)) {
		folders.insert(folders.end(), package_graph.begin(), package_graph.end());
		folders.push_back(application);
	}
	if ((!search || (search & 0x400)) && dll_folder && !dll_folder->empty()) folders.push_back(*dll_folder);
	if (!search || (search & 0x800)) folders.push_back(system_directory(wide));
	if (!search) {
		folders.push_back(u"C:\\Windows\\System");
		folders.push_back(u"C:\\Windows");
		if (!dll_folder) folders.push_back(directory);
		// The standard search order ends with the folders of the PATH variable.
		for (auto &folder : search_folders())
			folders.push_back(std::move(folder));
	}
	std::optional<Resolved> other;
	for (const auto &folder : folders) {
		auto found = resolve(folder + u"\\" + std::u16string(name));
		std::error_code error;
		if (!found || !found->exists || !std::filesystem::is_regular_file(found->host, error)) continue;
		if (!has_other_width(found->host, wide)) return found;
		if (!other) {
			other = std::move(found);
			other->other_width = true;
		}
	}
	return other;
}

std::u16string NativePaths::library_location(std::u16string_view image_path, std::u16string_view name, bool wide) const
{
	// The runtime's components stand where Windows keeps them, in the system directory, whatever folder serves them here.
	std::string lower;
	for (const auto character : name)
		lower.push_back(character >= u'A' && character <= u'Z' ? char(character + 32) : char(character));
	if (runtime_brings(lower))
		return system_directory(wide) + u"\\" + std::u16string(name);
	// So are Direct2D, DirectWrite and Windows Animation, served by files of other names, with or without the extension.
	const auto bare = lower.ends_with(".dll") ? lower.substr(0, lower.size() - 4) : lower;
	if (bare == "d2d1" || bare == "dwrite" || bare == "uianimation")
		return system_directory(wide) + u"\\" + std::u16string(bare.begin(), bare.end()) + u".dll";
	// A library a side-by-side assembly of the program's context declares comes from the assembly's folder.
	if (const auto folder = activation_contexts().library_folder(lower))
		return dos(*folder) + u"\\" + std::u16string(name);
	if (const auto found = find_library(image_path, name, wide))
		return dos(found->host);
	const auto program = full(image_path);
	auto beside = program.substr(0, program.find_last_of(u'\\') + 1);
	beside += name;
	if (const auto found = resolve(beside); found && found->exists)
		return beside;
	auto system = system_directory(wide) + u"\\";
	system += name;
	if (const auto found = resolve(system); found && found->exists)
		return system;
	return beside;
}

std::u16string NativePaths::user_name() const
{
	const char *login = std::getenv("USER");
	return from_utf8(login && *login ? login : "user");
}

std::u16string NativePaths::user_profile() const
{
	const auto profile = u"C:\\Users\\" + user_name();
	for (const auto *part : {u"", u"\\AppData\\Roaming", u"\\AppData\\Local\\Temp", u"\\Documents", u"\\Desktop"})
		if (const auto resolved = resolve(profile + part))
			std::filesystem::create_directories(resolved->host);
	return profile;
}

std::u16string NativePaths::temporary() const
{
	return user_profile() + u"\\AppData\\Local\\Temp\\";
}

bool NativePaths::set_current(std::u16string_view path)
{
	const auto resolved = resolve(path);
	if (!resolved || !resolved->exists || !std::filesystem::is_directory(resolved->host))
		return false;
	auto changed = full(path);
	const std::lock_guard guard(directory_lock);
	directory = std::move(changed);
	return true;
}

bool NativePaths::resolves_alone(std::u16string_view path) const
{
	// Most paths name their drive, which is all that counts here.
	if (path.size() > 2 && path[1] == u':' && path[2] == u'\\')
		return !wow64 && ((path[0] | 0x20) >= u'a' && (path[0] | 0x20) < u'z');
	const auto named = full(path);
	return !wow64 && !named.empty() && (named[0] | 0x20) != u'z';
}

std::u16string NativePaths::dos(const std::filesystem::path &host) const
{
	// A file of the program's layer has the name of the prefix file it stands for.
	bool in_layer = false;
	if (const auto relative = layer_relative(host, in_layer); in_layer)
		return dos(prefix.root() / relative);
	const auto relative = [&](const std::filesystem::path &root) -> std::optional<std::u16string> {
		const auto text = host.lexically_normal().string();
		const auto base = root.lexically_normal().string();
		const auto stripped = base.size() > 1 && base.back() == '/' ? base.substr(0, base.size() - 1) : base;
		if (stripped == "/" ? text.starts_with("/") : text == stripped || text.starts_with(stripped + "/")) {
			auto tail = from_utf8(text.substr(stripped == "/" ? 0 : stripped.size()));
			for (auto &character : tail)
				if (character == u'/')
					character = u'\\';
			return tail.empty() ? u"\\" : tail;
		}
		return std::nullopt;
	};
	if (const auto tail = relative(msix_store(prefix)))
		return std::u16string(windows_apps) + *tail;
	for (char16_t letter = u'a'; letter < u'z'; ++letter)
		if (const auto root = drive_root(letter))
			if (const auto tail = relative(*root))
				return std::u16string(1, char16_t(letter - 32)) + u":" + *tail;
	const auto tail = relative("/");
	return u"Z:" + tail.value_or(u"\\");
}

}
