#include "file_names.h"

#include "api.h"
#include "kernel_context.h"
#include "text.h"

#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_path_not_found = 3, error_invalid_handle = 6, error_not_enough_memory = 8, error_no_more_files = 18,
	error_handle_eof = 38, error_invalid_parameter = 87, error_invalid_name = 123, error_more_data = 234;
constexpr uint64_t invalid_handle = UINT64_MAX;

// Walks a folder for the entries with an inode. The listing tells each entry's, so only those that match are looked at.
void search(int folder, const std::filesystem::path &path, uint64_t device, uint64_t identifier, bool all, std::vector<std::filesystem::path> &found)
{
	DIR *const listing = ::fdopendir(folder);
	if (!listing) {
		::close(folder);
		return;
	}
	while (const auto *entry = ::readdir(listing)) {
		const std::string_view name(entry->d_name);
		if (name == "." || name == "..")
			continue;
		if (entry->d_ino == identifier) {
			struct stat about{};
			if (!::fstatat(::dirfd(listing), entry->d_name, &about, AT_SYMLINK_NOFOLLOW) && uint64_t(about.st_dev) == device && uint64_t(about.st_ino) == identifier)
				found.push_back(path / entry->d_name);
		}
		if (!all && !found.empty())
			break;
		if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN)
			continue;
		if (const int below = ::openat(::dirfd(listing), entry->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); below >= 0)
			search(below, path / entry->d_name, device, identifier, all, found);
		if (!all && !found.empty())
			break;
	}
	::closedir(listing);
}

// The names of one file that FindNextFileNameW still has to give, each from the root of the volume.
class FileNames : public KernelObject {
public:
	std::vector<std::u16string> names;
	size_t next = 0;
};

// A name into a buffer whose size, in characters, is behind a pointer; the size it takes goes back there either way.
bool put_name(ApiCall &call, uint64_t size, uint64_t buffer, const std::u16string &name)
{
	const uint32_t room = call.load<uint32_t>(size), needed = uint32_t(name.size() + 1);
	call.store<uint32_t>(size, needed);
	if (room < needed) {
		call.set_last_error(error_more_data);
		return false;
	}
	call.put_wide(buffer, name, needed);
	return true;
}

}

std::vector<std::filesystem::path> names_of_file(const NativePaths &paths, char16_t drive, uint64_t device, uint64_t identifier, bool all)
{
	std::vector<std::filesystem::path> found;
	const auto root = paths.resolve(std::u16string{drive, u':', u'\\'});
	// The host's own folders, on Z:, are not walked for a file.
	if (!root || !root->exists || drive == u'Z')
		return found;
	std::vector<std::filesystem::path> roots{root->host};
	if (const auto layer = paths.preferred(root->host); layer != root->host)
		roots.push_back(layer);
	for (const auto &folder : roots)
		if (all || found.empty())
			if (const int descriptor = ::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); descriptor >= 0)
				search(descriptor, folder, device, identifier, all, found);
	return found;
}

bool is_name_search(const NativeObjects &objects, uint64_t handle) { return bool(objects.object_as<FileNames>(handle)); }

void register_file_names_api(ApiRegistry &registry, KernelContext &context)
{
	auto &paths = context.paths;
	auto &objects = context.objects;
	// A file that is there, or the error a call on it ends with.
	const auto existing = [&paths](ApiCall &call, uint64_t name) -> std::optional<NativePaths::Resolved> {
		const auto resolved = paths.resolve(call.wide(name));
		if (resolved && !resolved->denied && resolved->exists)
			return resolved;
		call.fail(!resolved ? error_invalid_name : resolved->parent_exists ? error_file_not_found : error_path_not_found, invalid_handle);
		return std::nullopt;
	};
	registry.add("FindFirstFileNameW", 4, [&paths, &objects, existing](ApiCall &call) {
		if (call.u32(1) || !call[2] || !call[3]) {
			call.fail(error_invalid_parameter, invalid_handle);
			return;
		}
		const auto resolved = existing(call, call[0]);
		if (!resolved)
			return;
		struct stat about{};
		const auto full = paths.full(call.wide(call[0]));
		const auto list = std::make_shared<FileNames>();
		list->names.push_back(full.substr(2));
		if (!::stat(resolved->host.c_str(), &about) && !S_ISDIR(about.st_mode) && about.st_nlink > 1)
			for (const auto &host : names_of_file(paths, full[0], uint64_t(about.st_dev), uint64_t(about.st_ino), true))
				if (const auto name = paths.dos(host); name.size() > 2 && !equal_fold(name, full))
					list->names.push_back(name.substr(2));
		if (!put_name(call, call[2], call[3], list->names[0])) {
			call.ret(invalid_handle);
			return;
		}
		list->next = 1;
		const auto made = objects.add_object(list);
		if (made.status) {
			call.fail(error_not_enough_memory, invalid_handle);
			return;
		}
		call.ret(made.value);
	});
	registry.add("FindNextFileNameW", 3, [&objects](ApiCall &call) {
		const auto list = objects.object_as<FileNames>(call[0]);
		if (!list) {
			call.fail(error_invalid_handle);
			return;
		}
		if (list->next >= list->names.size()) {
			call.fail(error_handle_eof);
			return;
		}
		if (!put_name(call, call[1], call[2], list->names[list->next])) {
			call.ret(0);
			return;
		}
		++list->next;
		call.ret(1);
	});
	// A file has the stream of its content alone, ::$DATA, and a folder none.
	registry.add("FindFirstStreamW", 4, [&objects, existing](ApiCall &call) {
		if (call.u32(1) || !call[2] || call.u32(3)) {
			call.fail(error_invalid_parameter, invalid_handle);
			return;
		}
		const auto resolved = existing(call, call[0]);
		if (!resolved)
			return;
		struct stat about{};
		if (::stat(resolved->host.c_str(), &about) || S_ISDIR(about.st_mode)) {
			call.fail(error_handle_eof, invalid_handle);
			return;
		}
		// The handle is a search with nothing left, which FindClose closes.
		const auto made = objects.add_object(std::make_shared<FindObject>());
		if (made.status) {
			call.fail(error_not_enough_memory, invalid_handle);
			return;
		}
		constexpr size_t name_size = 296;
		call.store<uint64_t>(call[2], uint64_t(about.st_size));
		call.write(call[2] + 8, std::vector<uint8_t>(name_size * 2));
		call.put_wide(call[2] + 8, u"::$DATA", name_size);
		call.ret(made.value);
	});
	registry.add("FindNextStreamW", 2, [&objects](ApiCall &call) { call.fail(objects.object_as<FindObject>(call[0]) ? error_handle_eof : error_invalid_handle); });
	// Every volume is mounted at the root of its drive, and in no folder of another.
	registry.add("FindFirstVolumeMountPointW", 3, [&paths](ApiCall &call) {
		const auto volume = call.wide(call[0], 260);
		for (char16_t letter = u'A'; letter <= u'Z'; ++letter)
			if ((paths.drives() & (1U << (letter - u'A'))) && equal_fold(NativePaths::volume_name(letter), volume)) {
				call.fail(error_no_more_files, invalid_handle);
				return;
			}
		call.fail(error_path_not_found, invalid_handle);
	});
	registry.add("FindNextVolumeMountPointW", 3, [](ApiCall &call) { call.fail(error_invalid_handle); });
	registry.add("FindVolumeMountPointClose", 1, [](ApiCall &call) { call.fail(error_invalid_handle); });
}

}
