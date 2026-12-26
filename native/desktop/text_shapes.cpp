// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "text_shapes.h"

#include "nt/text.h"

#include <algorithm>

namespace raven {

namespace {

constexpr char16_t joining_mark = 0x200d, parting_mark = 0x200c, stretch = 0x0640;
constexpr uint16_t arabic_script = 0x1a, first_indic = 0x22, last_indic = 0x35;

// The numbers of SCRIPT_JUSTIFY.
enum Justification : uint8_t {
	justify_none = 0, justify_arabic_blank = 1, justify_character = 2, justify_blank = 4, justify_arabic = 7, justify_stretch = 8,
	justify_alef = 9, justify_heh = 10, justify_reh = 11, justify_beh = 12, justify_joined_reh = 13, justify_seen = 14
};

enum Form : size_t { alone, end, start, middle };

struct Character {
	char32_t code;
	size_t first, length;
};

bool mark(char32_t code)
{
	return text_direction_of(code) == TextDirection::mark;
}

bool joins_after(char32_t code)
{
	const auto *forms = code < 0x10000 ? letter_forms_of(char16_t(code)) : nullptr;
	return code == stretch || code == joining_mark || (forms && forms->forms[start]);
}

bool joins_before(char32_t code)
{
	const auto *forms = code < 0x10000 ? letter_forms_of(char16_t(code)) : nullptr;
	return code == stretch || code == joining_mark || (forms && forms->forms[end]);
}

uint8_t arabic_justification(char16_t letter, Form form)
{
	if (form == alone || form == start)
		return justify_none;
	switch (letter) {
	case 0x0622: case 0x0623: case 0x0625: case 0x0627:
		return justify_alef;
	case 0x0628: case 0x062a: case 0x062b: case 0x0646: case 0x064a: case 0x0626: case 0x067e: case 0x06cc:
		return form == middle ? justify_beh : justify_alef;
	case 0x0631: case 0x0632: case 0x0698:
		return justify_joined_reh;
	case 0x0633: case 0x0634: case 0x0635: case 0x0636:
		return justify_seen;
	case 0x0647:
		return justify_heh;
	default:
		return justify_arabic;
	}
}

bool hidden(char32_t code)
{
	const auto direction = text_direction_of(code);
	return direction == TextDirection::paragraph || direction == TextDirection::segment || direction == TextDirection::boundary ||
		direction >= TextDirection::left_embedding || (code >= 0x200b && code <= 0x200f);
}

// The one character that is a letter with a mark, or 0.
char16_t composed_character(char16_t letter, char16_t code)
{
	const char16_t both[]{letter, code};
	const auto together = normalize_unicode({both, 2}, true, false);
	return together && together->size() == 1 ? together->front() : u'\0';
}

std::u16string units_of(char32_t code)
{
	if (code < 0x10000)
		return std::u16string(1, char16_t(code));
	return {char16_t(0xd7c0 + (code >> 10)), char16_t(0xdc00 | (code & 0x3ff))};
}
