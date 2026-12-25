#include "file_security.h"

#include "access_token.h"
#include "paths.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <sys/stat.h>
#include <sys/xattr.h>

namespace raven {

namespace {

constexpr uint16_t dacl_present = 0x4, dacl_defaulted = 0x8, sacl_present = 0x10, dacl_asks_inheritance = 0x100, dacl_inherited = 0x400,
	dacl_protected = 0x1000, self_relative = 0x8000;
constexpr uint16_t dacl_bits = 0x150c, sacl_bits = 0x2a30;
constexpr uint8_t to_files = 0x1, to_folders = 0x2, stops_there = 0x4, only_below = 0x8, came_from_folder = 0x10;
constexpr uint32_t full_access = 0x1f01ffU, read_run = 0x1200a9U, modify = 0x1301bfU, generic_all = 0x10000000U;
constexpr uint32_t make_protected = 0x80000000U, make_unprotected = 0x20000000U;
constexpr uint32_t error_file_not_found = 2, error_path_not_found = 3, error_access_denied = 5, error_invalid_name = 123, error_invalid_owner = 1307;
constexpr size_t acl_header = 8, ace_sid = 8;
constexpr const char *attribute = "user.raven.security";

// An access list under construction.
class AccessList {
public:
	void add(std::span<const uint8_t> entry, uint8_t flags)
	{
		const size_t at = bytes.size();
		bytes.insert(bytes.end(), entry.begin(), entry.end());
		bytes[at + 1] = flags;
		++count;
		revision = std::max<uint8_t>(revision, entry[0] >= 5 && entry[0] <= 8 ? 4 : 2);
	}
	void add(uint8_t flags, uint32_t mask, const std::vector<uint8_t> &sid)
	{
		std::vector<uint8_t> entry(ace_sid);
		const auto size = uint16_t(ace_sid + sid.size());
		std::memcpy(entry.data() + 2, &size, 2);
		std::memcpy(entry.data() + 4, &mask, 4);
		entry.insert(entry.end(), sid.begin(), sid.end());
		add(entry, flags);
	}
	std::vector<uint8_t> take()
	{
		const auto size = uint16_t(bytes.size());
		bytes[0] = revision;
		std::memcpy(bytes.data() + 2, &size, 2);
		std::memcpy(bytes.data() + 4, &count, 2);
		return std::move(bytes);
	}

private:
	std::vector<uint8_t> bytes = std::vector<uint8_t>(acl_header);
	uint16_t count = 0;
	uint8_t revision = 2;
};

template<typename Work>
void each_entry(const std::vector<uint8_t> &acl, Work work)
{
	if (acl.size() < acl_header)
		return;
	uint16_t count, size;
	std::memcpy(&count, acl.data() + 4, 2);
	for (size_t at = acl_header; count-- && at + 4 <= acl.size(); at += size) {
		std::memcpy(&size, acl.data() + at + 2, 2);
		if (size < 4 || at + size > acl.size())
			return;
		work(std::span(acl).subspan(at, size));
	}
}

std::vector<uint8_t> users_group() { return make_sid(5, {21, 1000, 1000, 1000, 513}); }
