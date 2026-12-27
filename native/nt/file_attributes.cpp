#include "file_attributes.h"

#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <fcntl.h>
#include <span>
#include <string>
#include <string_view>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr const char *attribute_name = "user.DOSATTRIB";
constexpr uint32_t told = attribute_hidden | attribute_system;

}

// getxattrat(2), which Linux has since 6.13; without it a file in a folder is reached through the folder's entry in /proc.
static ssize_t attribute_at(int folder, const char *place, std::span<char> text)
{
	if (folder == AT_FDCWD)
		return ::getxattr(place, attribute_name, text.data(), text.size());
	static std::atomic<bool> known{true};
	if (known.load(std::memory_order_relaxed)) {
		struct {
			uint64_t value;
			uint32_t size, flags;
		} arguments{reinterpret_cast<uint64_t>(text.data()), uint32_t(text.size()), 0};
		constexpr long getxattrat_number = 464;
		const auto length = ::syscall(getxattrat_number, folder, place, 0, attribute_name, &arguments, sizeof arguments);
		if (length >= 0 || (errno != ENOSYS && errno != EPERM))
			return length;
		known.store(false, std::memory_order_relaxed);
	}
	const auto path = "/proc/self/fd/" + std::to_string(folder) + "/" + place;
	return ::getxattr(path.c_str(), attribute_name, text.data(), text.size());
}

std::optional<uint32_t> kept_file_attributes(const std::filesystem::path &path)
{
	return kept_file_attributes(AT_FDCWD, path.c_str());
}

std::optional<uint32_t> kept_file_attributes(int folder, const char *place)
{
	// "0x" and the number; Samba writes more behind it.
	std::array<char, 64> text{};
	const auto length = attribute_at(folder, place, text);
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
