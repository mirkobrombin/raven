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

void join_marks(Units &units)
{
	std::vector<size_t> marks;
	for (size_t i = 0; i < units.size(); ++i)
		if (units[i].script == joined_marks)
			marks.push_back(i);
	for (const auto i : marks) {
		if (!i || !takes_marks(units[i - 1].script))
			continue;
		const uint16_t own = units[i - 1].script;
		for (size_t at = i; at && units[at - 1].script == own; --at)
			units[at - 1].script = joined_marks;
	}
	const auto weak = [](TextDirection direction) {
		return direction == TextDirection::european_separator || direction == TextDirection::european_terminator || direction == TextDirection::common_separator ||
			direction == TextDirection::boundary || direction == TextDirection::blank || direction == TextDirection::neutral || direction == TextDirection::mark;
	};
	for (const auto i : marks) {
		if (units[i].direction != TextDirection::mark)
			continue;
		if (!i) {
			units[i].direction = TextDirection::left;
			units[i].joins = false;
		} else if (weak(units[i - 1].direction) && (units[i - 1].script == joined_marks || units[i - 1].script == blank_script)) {
			// A sign with a mark is written like a letter.
			units[i - 1].direction = units[i].direction = TextDirection::left;
		}
	}
}

void substitute_digits(Units &units, std::u16string_view text, const TextItemSettings &settings)
{
	const auto national = digits_of_language(settings.language & 0x3ff);
	if (!national)
		return;
	std::optional<uint16_t> letters;
	for (size_t i = 0; i < units.size(); ++i) {
		auto &unit = units[i];
		if (unit.direction == TextDirection::paragraph)
			letters.reset();
		else if (unit.direction <= TextDirection::arabic && unit.script != control_script)
			letters = text_scripts()[unit.script].language;
		if (text[i] < u'0' || text[i] > u'9')
			continue;
		unit.substituted = true;
		if (const auto wanted = settings.digits_by_context && letters ? digits_of_language(*letters) : national)
			unit.script = *wanted;
	}
}

bool needs_order(const Units &units, const TextItemSettings &settings)
{
	return settings.level || std::any_of(units.begin(), units.end(), [](const Unit &unit) {
		switch (unit.direction) {
		case TextDirection::right: case TextDirection::arabic: case TextDirection::arabic_number: case TextDirection::paragraph:
		case TextDirection::segment: case TextDirection::left_embedding: case TextDirection::left_override:
		case TextDirection::right_embedding: case TextDirection::right_override: case TextDirection::embedding_end:
			return true;
		default:
			return unit.substituted;
		}
	});
}

void take_run(Unit &unit, const Unit &from)
{
	unit.script = from.script;
	unit.level = from.level;
	unit.right = from.right;
	unit.layout = from.layout;
}

// Each character has the direction of its own script.
void order_by_script(Units &units)
{
	for (size_t i = 0; i < units.size(); ++i) {
		auto &unit = units[i];
		if ((unit.joins || unit.direction == TextDirection::mark) && i && units[i - 1].script != control_script) {
			if (unit.joins)
				unit.script = units[i - 1].script;
			unit.direction = units[i - 1].direction;
		}
		if ((unit.direction == TextDirection::right || unit.direction == TextDirection::arabic) && unit.script != control_script) {
			unit.level = 1;
			unit.right = unit.layout = true;
		} else if (unit.direction == TextDirection::arabic_number) {
			unit.level = 2;
			unit.layout = true;
		}
	}
	for (size_t i = 1; i < units.size(); ++i)
		if (units[i].script == blank_script && units[i - 1].script != control_script && units[i - 1].script != blank_script)
			take_run(units[i], units[i - 1]);
	const auto first = std::find_if(units.begin(), units.end(), [](const Unit &unit) { return unit.script != blank_script; });
	if (first != units.end() && first->script != control_script)
		std::for_each(units.begin(), first, [&](Unit &unit) { take_run(unit, *first); });
}

void find_embeddings(Units &units, const TextItemSettings &settings)
{
	uint8_t base = settings.level, level = base;
	bool told = settings.overridden;
	std::vector<uint8_t> outer;
	for (size_t i = 0; i < units.size(); ++i) {
		auto &unit = units[i];
		if (unit.direction == TextDirection::paragraph) {
			// Only the first line keeps a deeper level and the direction the program told.
			base &= 1;
			level = base;
			told = false;
			outer.clear();
		}
		unit.embedding = unit.direction == TextDirection::segment ? base & 1 : level;
		unit.told = told;
		const bool begins_right = unit.direction == TextDirection::right_embedding || unit.direction == TextDirection::right_override;
		if (begins_right || unit.direction == TextDirection::left_embedding || unit.direction == TextDirection::left_override) {
			outer.push_back(level);
			level = uint8_t(std::min(62, level + (bool(level & 1) == begins_right ? 2 : 1)));
			told = unit.direction == TextDirection::right_override || unit.direction == TextDirection::left_override;
			unit.turns_right = begins_right;
		} else if (unit.direction == TextDirection::embedding_end) {
			unit.turns_right = !outer.empty() && (level & 1);
			if (i + 1 < units.size()) {
				units[i + 1].after_end = true;
				units[i + 1].ended = level;
			}
			if (!outer.empty()) {
				level = outer.back();
				told = false;
				outer.pop_back();
			}
		}
	}
}

void find_parts(Units &units, const TextItemSettings &settings)
{
	bool after_arabic = settings.arabic_numbers;
	for (size_t i = 0; i < units.size(); ++i) {
		auto &unit = units[i];
		if (unit.direction == TextDirection::mark || unit.joins) {
			if (i && units[i - 1].part != Part::paragraph && units[i - 1].part != Part::embedding && units[i - 1].part != Part::segment) {
				unit.part = units[i - 1].part;
				unit.direction = units[i - 1].direction;
				if (unit.joins)
					unit.script = units[i - 1].script;
			} else {
				unit.direction = TextDirection::neutral;
			}
			continue;
		}
		switch (unit.direction) {
		case TextDirection::left: unit.part = Part::left; after_arabic = false; break;
		case TextDirection::right: unit.part = Part::right; after_arabic = false; break;
		case TextDirection::arabic: unit.part = Part::right; after_arabic = true; break;
		case TextDirection::european_number:
			unit.part = after_arabic ? Part::arabic_letter_number : Part::number;
			if (settings.numbers_apart && !unit.substituted) {
				unit.part = Part::left;
				if (unit.script == digit_script)
					unit.script = latin_script;
			}
			break;
		case TextDirection::arabic_number: unit.part = Part::arabic_number; break;
		case TextDirection::paragraph: unit.part = Part::paragraph; break;
		case TextDirection::segment: unit.part = Part::segment; break;
		case TextDirection::left_embedding: case TextDirection::left_override: case TextDirection::right_embedding:
		case TextDirection::right_override: case TextDirection::embedding_end: unit.part = Part::embedding; break;
		default: break;
		}
	}
}

bool number(Part part)
{
	return part == Part::number || part == Part::arabic_letter_number || part == Part::arabic_number;
}
