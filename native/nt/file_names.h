#pragma once

#include "paths.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace raven {

struct KernelContext;
class ApiRegistry;
class NativeObjects;

// The names a file has on a drive of the prefix, found by its identifier (the host inode, on the device of the drive's folder), the first
// one alone or all of them.
std::vector<std::filesystem::path> names_of_file(const NativePaths &paths, char16_t drive, uint64_t device, uint64_t identifier, bool all);
// Whether a handle is a search for the names of a file, which FindClose closes as it does the others.
bool is_name_search(const NativeObjects &objects, uint64_t handle);
// The other names and the streams of a file, and the folders volumes are mounted at.
void register_file_names_api(ApiRegistry &registry, KernelContext &context);

}
