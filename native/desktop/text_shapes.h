#pragma once

#include "text_items.h"

#include <functional>
#include <string>

namespace raven {

// One glyph of a run, told by the characters a font has it under, and the characters of the text it stands for.
struct ShapedGlyph {
	std::u16string shown;
	size_t first = 0, count = 0;
	// SCRIPT_VISATTR: how the glyph takes part when a line is stretched, whether it begins a cluster, and the marks and hidden ones.
	uint8_t justification = 2;
	bool starts = true, mark = false, hidden = false;
};

// Whether a font has a character.
using HasCharacter = std::function<bool(char16_t)>;

// The glyphs of a run in the order of its characters: letters joined to their neighbours, marks on their letters and brackets turned round.
std::vector<ShapedGlyph> shape_text(std::u16string_view text, const TextItem &item, bool mirrors, const HasCharacter &has);

// SCRIPT_LOGATTR of the characters of a run: where a line and a word may end, what is blank and where the caret stops.
std::vector<uint8_t> text_breaks(std::u16string_view text, uint16_t script);
// The same of a whole line, whose runs begin words by what stands before them.
std::vector<uint8_t> line_breaks(std::u16string_view text, const TextItemSettings &settings);

// A line of text as it is seen: its glyphs from the left, and the level of each character.
struct VisualText {
	std::vector<ShapedGlyph> glyphs;
	std::vector<uint8_t> levels;
};
VisualText visual_text(std::u16string_view text, const TextItemSettings &settings, const HasCharacter &has);

// Whether characters of a text change places or forms when it is shown.
bool needs_visual_order(std::u16string_view text);

}
