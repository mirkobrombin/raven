#pragma once

#include "api.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace raven {

class NativePaths;

constexpr uint32_t want_owner = 1, want_group = 2, want_dacl = 4, want_sacl = 8, want_label = 0x10;
// PROTECTED_DACL_SECURITY_INFORMATION and UNPROTECTED_DACL_SECURITY_INFORMATION.
constexpr uint32_t make_protected = 0x80000000U, make_unprotected = 0x20000000U;

// A descriptor taken apart. A list that is present but holds no bytes is null, which leaves the object open to everyone.
struct SecurityDescriptor {
	uint16_t control = 0;
	std::vector<uint8_t> owner, group, sacl, dacl;

	// The descriptor as one self-relative block, with the parts asked for.
	std::vector<uint8_t> image(uint32_t wanted = 0xf) const;
};

// The bytes of a SID and of an access list of the program; none at a null address.
std::vector<uint8_t> sid_at(ApiCall &call, uint64_t address);
std::vector<uint8_t> acl_at(ApiCall &call, uint64_t address);

// The descriptor at an address of the program, absolute or self-relative.
std::optional<SecurityDescriptor> security_descriptor_at(ApiCall &call, uint64_t address);

// The security of a file or folder. What a program sets stays with the file, in an extended attribute of the host's; the entries a folder
// passes on are worked out when they are asked for, so that they follow the folder's list. The lists are kept and answered, not enforced:
// the host's permissions decide what opens.
SecurityDescriptor file_security(const NativePaths &paths, std::u16string_view path, bool directory);

// Changes the parts `information` names and answers a Windows error. With `inherits` the entries that come from the folder are worked out
// anew unless the list is protected, as SetNamedSecurityInfo does; without it the list is kept as given.
uint32_t change_file_security(const NativePaths &paths, std::u16string_view path, uint32_t information, const SecurityDescriptor &given, bool inherits);

// Gives a copy of a file or folder the security kept with the first.
void copy_file_security(const std::filesystem::path &from, const std::filesystem::path &to);

// Keeps the descriptor a program gives in the SECURITY_ATTRIBUTES of a file or folder it has just made.
void keep_created_security(ApiCall &call, const NativePaths &paths, std::u16string_view path, uint64_t attributes);

}
