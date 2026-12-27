#pragma once

#include "prefix.h"

#include <dirent.h>
#include <sys/stat.h>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raven {

// Windows path semantics over a prefix: C: is the prefix drive, other letters map to drive_<letter>, and Z: shows the host paths the
// sandbox grants at their host spelling.
class NativePaths {
public:
	explicit NativePaths(const NativePrefix &prefix);
	~NativePaths();
	NativePaths(const NativePaths &) = delete;
	NativePaths &operator=(const NativePaths &) = delete;
	// lstat (or stat, when it follows a link) of a host path: one on a drive of the prefix is read from the drive's folder, held open, so
	// the kernel walks only the path below it instead of every folder of the prefix's own path at each call.
	int status(const std::filesystem::path &host, struct stat &result, bool follow) const;
	// The folder a host path is looked at from that way, or AT_FDCWD, and its place there, which points into `host`.
	std::pair<int, const char *> place(const std::filesystem::path &host) const;
	// Read beside the turn as well, while the turn may change it (see resolves_alone).
	std::u16string current() const { const std::lock_guard guard(directory_lock); return directory; }
	const NativePrefix &native_prefix() const { return prefix; }
	// The directory must exist; the stored form is a full path without a trailing separator (except for roots).
	bool set_current(std::u16string_view path);
	bool set_dll_directory(std::optional<std::u16string> path);
	const std::optional<std::u16string> &dll_directory() const { return dll_folder; }
	// Full drive-qualified path without "." or ".." parts and with backslashes; empty when the text is not a path.
	std::u16string full(std::u16string_view path) const;
	struct Resolved {
		std::filesystem::path host;
		bool exists = false;
		// Every directory above the final component exists, so a new file can be created.
		bool parent_exists = false;
		// A host path the sandbox does not grant: it reads as missing to every caller and stands for a place nothing can be made in.
		bool denied = false;
		// False for a path the sandbox grants only for reading.
		bool writable = true;
		// A library found by its name whose code is for programs of the other width.
		bool other_width = false;
	};
	std::optional<Resolved> resolve(std::u16string_view path) const;
	// Whether resolve may find the path beside the turn, while the turn changes what it reads: not on the host drive, whose refusals the
	// sandbox records, nor with WOW64's redirection, which the thread turns off and on.
	bool resolves_alone(std::u16string_view path) const;
	// Whether a host file or folder appears in the listing of its folder: everything in the prefix's drives, only what the sandbox grants
	// or leads to on Z:.
	bool listed(const std::filesystem::path &host) const;
	// Whether a host file or folder may be changed: everything in the prefix's drives, only what the sandbox grants for writing on Z:.
	bool changeable(const std::filesystem::path &host) const;
	// Whether the path is in a folder of the prefix that holds the packages, which no program changes.
	bool in_package_store(const std::filesystem::path &host) const;
	// A folder of the prefix, or of the program's layer, where the host really finds it with the links on its way followed, spelled from
	// the root it lies in; none when it lies in neither. The host resolves a relative link from there.
	std::optional<std::filesystem::path> real_folder(const std::filesystem::path &folder) const;
	// Whether a host path lies in a drive of the prefix or of the program's layer, without following links: not in the prefix's own
	// files beside them (the registry, the package stores). Where a link may lead.
	bool in_drives(const std::filesystem::path &host) const;
	// Whether a host path lies in the prefix (its drives and its own files: the registry, the keys, the package stores), or in the layer
	// of the program's own, without following links.
	bool in_prefix(const std::filesystem::path &host) const;
	// Whether every program of the prefix sees a host path as it is: in the prefix's drives, neither in the program's layer nor a file
	// it does not own, which a change copies to its layer (prepare_change).
	bool shared(const std::filesystem::path &host) const;
	// The layer of an installed program (apps.h): the host path that holds a prefix file or folder for it, its layer's copy when there is one.
	std::filesystem::path preferred(const std::filesystem::path &host) const;
	// What a program finds in a folder: the wanted names, each with the host path that holds it for the program. A name on both sides of
	// the program's layer is the layer's; one it deleted is not there. Nothing, with errno, when `listing`, the open folder, cannot be read.
	struct Entry {
		std::u16string name;
		std::filesystem::path host;
	};
	std::optional<std::vector<Entry>> entries(const std::filesystem::path &directory, DIR *listing,
		const std::function<bool(std::u16string_view)> &wanted) const;
	// Readies a path for a change: a prefix file or folder the program does not own is copied to its layer first, when `copy` asks for
	// its content, and the path names the copy from then on; a new one is made in the layer. A folder is copied with what it holds only
	// for a move (`tree`). False when the copy fails.
	bool prepare_change(Resolved &resolved, bool copy = true, bool tree = false) const;
	// Removes a file or an empty folder: a prefix one the program does not own is only hidden from it. Zero or the host error.
	int remove(const std::filesystem::path &host, bool directory) const;
	// Removes a file or a folder with everything in it, the same way.
	bool remove_tree(const std::filesystem::path &host) const;
	// A path a call is about to change: none when the sandbox grants it only for reading, or not at all, which the log notes; otherwise
	// readied for the change as prepare_change does.
	std::optional<Resolved> resolve_change(std::u16string_view path, bool copy = true, bool tree = false) const;
	// DOS spelling of a host path inside a mapped drive.
	std::u16string dos(const std::filesystem::path &host) const;
	// User name shown to the guest; the host login name keeps profiles of different accounts apart.
	std::u16string user_name() const;
	// C:\Users\<user>, created on first use together with AppData\Roaming and AppData\Local\Temp.
	std::u16string user_profile() const;
	std::u16string temporary() const;
	// Where a program of the given width finds the system's libraries: System32, or SysWOW64 for a 32-bit program.
	static std::u16string system_directory(bool wide) { return wide ? u"C:\\Windows\\System32" : u"C:\\Windows\\SysWOW64"; }
	// The file a library loaded by name came from, in the loader's search order: beside the program, then in the system directory.
	std::u16string library_location(std::u16string_view image_path, std::u16string_view name, bool wide) const;
	// The first file of a name in the folders of the search. One of the other width is passed over, and answered only where no folder has
	// another, as on Windows: a program finds its library beside that of another program, and learns of a wrong one where that is all there is.
	std::optional<Resolved> find_library(std::u16string_view image_path, std::u16string_view name, bool wide, uint32_t flags = 0) const;
	// A 32-bit program sees SysWOW64 where it names System32, and System32 where it names Sysnative, while redirection is on.
	void set_wow64(bool enabled) { wow64 = enabled; }
	// Turns redirection on or off and tells whether it was on.
	bool redirect(bool enabled) { return std::exchange(redirecting, enabled); }
	// The roots of the virtual application packages installed in the prefix, asked for when a path is missing: a file such a package
	// keeps under its Root\VFS folder appears at the place it stands for, as the App-V file system shows it to the package's programs.
	void set_package_roots(std::function<std::vector<std::u16string>()> source) { package_roots = std::move(source); }
	// The program's PATH as it is now, which the standard library search ends with.
	void set_search_path(std::function<std::u16string()> source) { search_path = std::move(source); }
	// The folders of a packaged app's package graph, which its libraries are looked for in before the program's folder.
	void set_package_graph(std::vector<std::u16string> folders) { package_graph = std::move(folders); }
	bool packaged() const { return !package_graph.empty(); }
	// The folders of the program's PATH as it is now, where the standard searches for programs and libraries end.
	std::vector<std::u16string> search_folders() const { return search_path ? path_folders(search_path()) : std::vector<std::u16string>(); }
	// The folders of a PATH value: separated by semicolons, empty entries skipped, surrounding quotes removed.
	static std::vector<std::u16string> path_folders(std::u16string_view value);
	// The value of a variable in an environment block ("NAME=VALUE" entries each ended by a zero), the name compared without case.
	static std::optional<std::u16string> environment_value(std::u16string_view block, std::u16string_view name);
	// True for the DOS device names that are not files (NUL, CON, ...), optionally behind \\.\ or \\?\.
	static bool device(std::u16string_view path);
	// The volume a drive is, by its \\?\Volume{GUID}\ name: the GUID is made from the drive letter, so a drive is the same volume
	// every time. A path may start with that name instead of the drive.
	static std::u16string volume_name(char16_t letter);
	// The volume's device, \Device\HarddiskVolumeN: drive C is the first volume and the drives after it follow in letter order (A and B
	// come last), so each letter has its own number every time.
	static std::u16string volume_device(char16_t letter);
	// A Win32 path in the NT namespace as the object manager names files: a drive path on its volume's device, a UNC path on the
	// network redirector's (\Device\Mup), a folder without its closing backslash unless it is a volume's root; empty for anything else.
	static std::u16string device_path(std::u16string_view dos);
	// The drives the prefix has, one bit for each letter from A: C: always, Z: while the sandbox grants a host path, and any other
	// letter with a folder behind it.
	uint32_t drives() const;

private:
	const NativePrefix &prefix;
	std::u16string directory;
	mutable std::mutex directory_lock;
	std::optional<std::u16string> dll_folder;
	bool wow64 = false, redirecting = true;
	std::function<std::vector<std::u16string>()> package_roots;
	std::function<std::u16string()> search_path;
	std::vector<std::u16string> package_graph;
	std::optional<std::filesystem::path> drive_root(char16_t letter) const;
	// The folder of each drive of the prefix from C: to Y:, opened at its first use (O_PATH); -1 until then.
	mutable std::array<std::atomic<int>, 23> drive_folders;
	// The prefix's own folder, held open likewise.
	mutable std::atomic<int> prefix_folder{-1};
	int root_folder() const;
	std::optional<Resolved> resolve_direct(const std::u16string &path) const;
	// The path relative to the prefix of a prefix or layer host path, and which of them it is in; empty outside both.
	std::string layer_relative(const std::filesystem::path &host, bool &in_layer) const;
	const std::filesystem::path &layer_root() const;
	void apply_layer(Resolved &result, bool followed = false, bool straight = false) const;
	// A prefix path with the links to folders of the prefix on its way followed: the last name too when `whole`.
	std::filesystem::path through_links(const std::filesystem::path &host, bool whole = false) const;
	std::optional<Resolved> resolve_virtual(const std::u16string &path) const;
	std::u16string redirected(std::u16string path) const;
};

}
