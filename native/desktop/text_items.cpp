// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "text_items.h"

#include <algorithm>
#include <optional>

namespace raven {

namespace {

constexpr uint16_t undefined_script = 0, blank_script = 1, neutral_script = 2, sign_script = 3, digit_script = 4, latin_script = 5,
	control_script = 0x17, joined_marks = 0x49, mathematical_script = 0x51, symbol_script = 0x58, variation_script = 0x5d;
constexpr uint16_t english = 9;

std::optional<uint16_t> digits_of_language(uint16_t language)
{
	if (language == english)
		return {};
	const auto scripts = text_scripts();
	for (size_t i = 0; i < scripts.size(); ++i)
		if ((scripts[i].flags & TextScript::numeric) && scripts[i].language == language && language)
			return uint16_t(i);
	return {};
}

// What a character does to the direction of a text once the rules for numbers have been applied.
enum class Part : uint8_t { left, right, number, arabic_letter_number, arabic_number, paragraph, segment, embedding, neutral };

struct Unit {
	TextDirection direction;
	char32_t code = 0;
	Part part = Part::neutral;
	uint16_t script = 0;
	bool joins = false, substituted = false;
	uint8_t embedding = 0, level = 0;
	bool told = false;
	// The direction an embedding begins or ends.
	bool turns_right = false;
	bool after_end = false;
	uint8_t ended = 0;
	bool resolved_right = false;
	bool right = false, layout = false;
};

using Units = std::vector<Unit>;

Units read_units(std::u16string_view text)
{
	Units units;
	units.reserve(text.size());
	while (units.size() < text.size()) {
		const auto [code, length] = text_character(text, units.size());
		Unit unit;
		unit.code = code;
		unit.direction = text_direction_of(code);
		unit.script = text_script_of(code);
		unit.joins = code == 0x200c || code == 0x200d || unit.script == joined_marks || unit.script == variation_script;
		units.insert(units.end(), length, unit);
	}
	return units;
}

// Whether a mark makes the run of letters or signs before it one of marked text; other scripts keep their marks.
bool takes_marks(uint16_t script)
{
	return (script >= neutral_script && script <= 0xa) || script == 0xc || script == mathematical_script || script == symbol_script || script == 0xc3;
}
