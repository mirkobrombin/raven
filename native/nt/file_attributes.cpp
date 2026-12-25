#include "file_attributes.h"

#include <array>
#include <charconv>
#include <cstdio>
#include <string_view>
#include <sys/xattr.h>

namespace raven {

namespace {

constexpr const char *attribute_name = "user.DOSATTRIB";
constexpr uint32_t told = attribute_hidden | attribute_system;

}

std::optional<uint32_t> kept_file_attributes(const std::filesystem::path &path)
{
	// "0x" and the number; Samba writes more behind it.
	std::array<char, 64> text{};
	const auto length = ::getxattr(path.c_str(), attribute_name, text.data(), text.size());
	if (length < 3 || std::string_view(text.data(), 2) != "0x")
		return std::nullopt;
	uint32_t value = 0;
	if (std::from_chars(text.data() + 2, text.data() + length, value, 16).ec != std::errc())
		return std::nullopt;
	return value;
}

void keep_file_attributes(const std::filesystem::path &path, bool directory, uint32_t attributes)
{
	const uint32_t kept = attributes & (told | (directory ? attribute_readonly : 0));
	const auto name = path.filename().native();
	// A name that starts with a dot is hidden unless a program says otherwise.
	const bool dotted = name.size() > 1 && name[0] == '.' && name != "..";
	if (kept || dotted) {
		std::array<char, 16> text;
		const int length = std::snprintf(text.data(), text.size(), "0x%x", kept);
		::setxattr(path.c_str(), attribute_name, text.data(), size_t(length), 0);
	} else
		::removexattr(path.c_str(), attribute_name);
}

void copy_file_attributes(const std::filesystem::path &from, const std::filesystem::path &to)
{
	std::array<char, 256> text;
	const auto length = ::getxattr(from.c_str(), attribute_name, text.data(), text.size());
	if (length > 0)
		::setxattr(to.c_str(), attribute_name, text.data(), size_t(length), 0);
	else
		::removexattr(to.c_str(), attribute_name);
}

}
