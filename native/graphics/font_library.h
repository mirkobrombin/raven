#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// Where a face GDI draws with is: a font file of the host, or the bytes a program gave.
struct FontSource {
	std::string path;
	std::shared_ptr<const std::vector<uint8_t>> bytes;
	int index = 0;
	uint32_t weight = 400;
	bool italic = false;
	bool fixed = false;
};

// Where the text finds the fonts beyond the bundled ones: find as find_font_source, and a number that changes with what it finds.
struct FontLibrary {
	std::function<std::optional<FontSource>(std::u16string_view name, uint32_t weight, bool italic, bool added_only)> find;
	std::function<uint32_t()> state;
};

// The face of a family, or the one of that full name, nearest to a weight and slant. The fonts a program added come before the installed
// ones, which are looked through only when asked for, as finding them reads every font file.
std::optional<FontSource> find_font_source(std::u16string_view name, uint32_t weight, bool italic, bool added_only);
// Another number after a program adds or removes a font.
uint32_t font_library_state();

}
