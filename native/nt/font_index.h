#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// What a look through the installed fonts found, kept in a file of the prefix with the folders and files it looked at: opening every font
// takes a program long, and asking whether any of them changed does not.
class FontIndex {
public:
	// The facts in the file, while each place is as it was when they were found and `about`, what the look depended on, is the same.
	static std::optional<std::vector<uint8_t>> load(const std::filesystem::path &file, std::string_view about);
	// A folder or a file the look depends on, there or not.
	void saw(const std::filesystem::path &path);
	void save(const std::filesystem::path &file, std::string_view about, std::span<const uint8_t> facts) const;

	// How a place stands: its size and when it last changed, in nanoseconds; both negative for one that is not there.
	struct Stand {
		int64_t size = -1, changed = -1;
		bool operator==(const Stand &) const = default;
	};

private:
	std::vector<std::pair<std::string, Stand>> places;
};

}
