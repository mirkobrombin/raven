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
