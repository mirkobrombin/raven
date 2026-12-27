#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

namespace raven {

constexpr uint32_t attribute_readonly = 0x1, attribute_hidden = 0x2, attribute_system = 0x4, attribute_directory = 0x10, attribute_archive = 0x20,
	attribute_normal = 0x80, attribute_reparse = 0x400;

// The attributes of a file that the host's permissions do not tell: hidden, system and, for a folder, read-only. They stay with the file in
// the extended attribute Samba and other runtimes keep them in. None where a program never set them.
std::optional<uint32_t> kept_file_attributes(const std::filesystem::path &path);
// The same for a file named from a folder's descriptor, or AT_FDCWD.
std::optional<uint32_t> kept_file_attributes(int folder, const char *place);
void keep_file_attributes(const std::filesystem::path &path, bool directory, uint32_t attributes);

// Gives a copy of a file the attributes kept with the first.
void copy_file_attributes(const std::filesystem::path &from, const std::filesystem::path &to);

}
