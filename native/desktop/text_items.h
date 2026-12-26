#pragma once

#include "text_data.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace raven {

struct TextItem {
	size_t first = 0;
	uint16_t script = 0;
	uint8_t level = 0;
	// Written from the right; stands in such a run; the direction was told by the program.
	bool right = false, layout_right = false, overridden = false;
	bool same_run(const TextItem &other) const
	{
		return script == other.script && level == other.level && right == other.right && layout_right == other.layout_right &&
			overridden == other.overridden;
	}
};

struct TextItemSettings {
	uint8_t level = 0;
	bool overridden = false, arabic_numbers = false;
	// Digits take the shapes of a language, or those of the letters before them.
	bool national_digits = false, digits_by_context = false;
	uint16_t language = 0;
	bool numbers_apart = false, neutrals_apart = false, merge_neutrals = false;
};

struct TextItems {
	std::vector<TextItem> items;
	// Whether the text needed the bidirectional algorithm.
	bool ordered = false;
};

// Divides a text into runs of one script and direction, as ScriptItemize does. Without settings each run has the direction of its script.
TextItems divide_text(std::u16string_view text, const TextItemSettings *settings);

// Whether a language writes numbers with digits of its own.
bool has_digits(uint16_t language);

// The runs in the order they are seen from the left, by the index each has in the text.
std::vector<int32_t> visual_order(std::span<const uint8_t> levels);

}
