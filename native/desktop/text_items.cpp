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

// Signs between two numbers and beside one belong to them.
void join_numbers(Units &units)
{
	for (size_t i = 1; i + 1 < units.size(); ++i) {
		const auto &before = units[i - 1], &after = units[i + 1];
		const bool separates = units[i].part == Part::neutral && before.part == after.part && before.embedding == after.embedding &&
			((units[i].direction == TextDirection::european_separator && before.part == Part::number) ||
				(units[i].direction == TextDirection::common_separator && number(before.part)));
		if (separates) {
			units[i].part = before.part;
			units[i].script = before.script;
		}
	}
	const auto sign = [&](size_t i) { return units[i].part == Part::neutral && units[i].direction == TextDirection::european_terminator; };
	for (size_t i = 0; i < units.size(); ++i) {
		if (!sign(i))
			continue;
		size_t end = i;
		while (end < units.size() && sign(end))
			++end;
		const bool before = i && units[i - 1].part == Part::number, after = end < units.size() && units[end].part == Part::number;
		if (before || after) {
			const uint16_t script = units[before ? i - 1 : end].script;
			for (size_t one = i; one < end; ++one) {
				units[one].part = Part::number;
				units[one].script = script;
			}
		}
		i = end - 1;
	}
}

// Both brackets of a pair run with the text of the line when some of it stands inside, or numbers alone do; and against it when all inside
// does and so does the text on either side.
void pair_brackets(Units &units, const TextItemSettings &settings)
{
	struct Pair {
		size_t first, last;
	};
	std::vector<Pair> pairs;
	std::vector<size_t> open;
	for (size_t i = 0; i < units.size(); ++i) {
		if (units[i].part == Part::paragraph)
			open.clear();
		const auto other = units[i].part == Part::neutral ? paired_bracket(units[i].code) : 0;
		if (!other)
			continue;
		if (opens_pair(units[i].code)) {
			// Unicode gives up on pairs deeper than this.
			if (open.size() == 63)
				break;
			open.push_back(i);
			continue;
		}
		const auto found = std::find_if(open.rbegin(), open.rend(), [&](size_t at) { return units[at].code == other && units[at].embedding == units[i].embedding; });
		if (found == open.rend())
			continue;
		pairs.push_back({*found, i});
		open.erase(found.base() - 1, open.end());
	}
	std::sort(pairs.begin(), pairs.end(), [](const Pair &a, const Pair &b) { return a.first < b.first; });
	for (const auto &pair : pairs) {
		const uint8_t embedding = units[pair.first].embedding;
		const Part along = embedding & 1 ? Part::right : Part::left, against = embedding & 1 ? Part::left : Part::right;
		bool has_along = false, has_against = false, has_number = false;
		for (size_t i = pair.first + 1; i < pair.last; ++i) {
			has_number |= number(units[i].part);
			has_along |= units[i].part == along && units[i].embedding == embedding;
			has_against |= units[i].part == against && units[i].embedding == embedding;
		}
		if (!has_along && !has_against && !has_number)
			continue;
		Part taken = along;
		if (!has_along && has_against) {
			Part before = settings.level & 1 ? Part::right : Part::left, after = along;
			for (size_t i = pair.first; i; --i) {
				const Part part = units[i - 1].part;
				if (part == Part::left || part == Part::right || part == Part::arabic_number) {
					before = part == Part::left ? Part::left : Part::right;
					break;
				}
				if (part == Part::paragraph || part == Part::segment || part == Part::embedding || (part == Part::neutral && settings.neutrals_apart)) {
					before = along;
					break;
				}
			}
			for (size_t i = pair.last + 1; i < units.size(); ++i) {
				const Part part = units[i].part;
				if (part == Part::neutral || part == Part::embedding)
					continue;
				if (part == Part::left || part == Part::right)
					after = part;
				else if (part == Part::arabic_number)
					after = Part::right;
				break;
			}
			if (before == against || after == against)
				taken = against;
		}
		units[pair.first].part = units[pair.last].part = taken;
	}
}

void resolve_directions(Units &units, const TextItemSettings &settings)
{
	const auto base = [&](size_t i) { return bool(units[i].embedding & 1); };
	bool context = settings.level & 1;
	const auto following = [&](size_t i, size_t next) {
		if (next == units.size() || units[next].part == Part::paragraph || units[next].part == Part::segment)
			return base(i);
		if (units[next].part == Part::number || units[next].part == Part::arabic_letter_number)
			return context;
		return units[next].part != Part::left;
	};
	const auto skip = [&](size_t i, bool embeddings) {
		while (i < units.size() && (units[i].part == Part::neutral || (embeddings && units[i].part == Part::embedding)))
			++i;
		return i;
	};
	for (size_t i = 0; i < units.size();) {
		auto &unit = units[i];
		switch (unit.part) {
		case Part::left: case Part::right:
			unit.resolved_right = context = unit.part == Part::right;
			break;
		case Part::arabic_number:
			unit.layout = context = true;
			break;
		case Part::number: case Part::arabic_letter_number:
			unit.layout = context;
			break;
		case Part::paragraph: case Part::segment:
			unit.resolved_right = context = base(i);
			break;
		case Part::embedding: {
			const bool next = following(i, skip(i, true));
			unit.resolved_right = context == next ? context : base(i);
			context = unit.direction == TextDirection::embedding_end ? base(i) : unit.turns_right;
			break;
		}
		case Part::neutral: {
			const size_t end = skip(i, false);
			const bool next = following(i, skip(end, true)), agreed = context == next && !settings.neutrals_apart;
			const bool wanted = agreed ? context : base(i);
			const size_t first = i;
			for (; i < end; ++i) {
				if (settings.neutrals_apart && units[i].after_end)
					units[i].embedding = units[i].ended;
				units[i].resolved_right = agreed ? wanted : base(i);
			}
			if (settings.neutrals_apart)
				context = base(first);
			continue;
		}
		}
		++i;
	}
}

void find_levels(Units &units)
{
	for (size_t i = 0; i < units.size(); ++i) {
		auto &unit = units[i];
		const bool odd = unit.embedding & 1;
		if (unit.told) {
			unit.level = unit.embedding;
			if (odd)
				unit.layout = true;
			else if (unit.part == Part::arabic_number)
				unit.layout = i && ((!number(units[i - 1].part) && units[i - 1].resolved_right) ||
					(units[i - 1].part == Part::arabic_number && units[i - 1].layout));
		} else if (number(unit.part)) {
			unit.level = uint8_t(unit.embedding + (odd ? 1 : 2));
		} else {
			unit.level = uint8_t(unit.embedding + (odd != unit.resolved_right));
		}
		if (unit.part == Part::embedding)
			unit.right = unit.layout = unit.turns_right;
		else if (unit.level & 1)
			unit.right = unit.layout = true;
		else if (!number(unit.part))
			unit.layout = false;
	}
}

// A blank goes with the text before it, or else with the one after it, when they run alike.
void join_blanks(Units &units)
{
	const auto takes = [](const Unit &unit, const Unit &other) {
		return other.level == unit.level && other.right == unit.right && other.script != control_script && other.script != blank_script;
	};
	for (size_t i = 1; i < units.size(); ++i)
		if (units[i].script == blank_script && takes(units[i], units[i - 1]) && units[i].layout == units[i - 1].layout)
			take_run(units[i], units[i - 1]);
	for (size_t i = units.size(); i-- > 1;)
		if (units[i - 1].script == blank_script && takes(units[i - 1], units[i]))
			take_run(units[i - 1], units[i]);
}

void merge_neutrals(Units &units)
{
	const auto kept = [](uint16_t script) {
		return script == control_script || script == blank_script || script == undefined_script || script == symbol_script;
	};
	for (size_t i = 1; i < units.size(); ++i)
		if (units[i].script >= neutral_script && units[i].script <= digit_script && units[i].level == units[i - 1].level && !kept(units[i - 1].script))
			units[i].script = units[i - 1].script;
	for (size_t i = units.size(); i-- > 1;) {
		auto &unit = units[i - 1];
		const auto &next = units[i];
		if (unit.level != next.level)
			continue;
		if ((unit.script == neutral_script || unit.script == sign_script) && !kept(next.script))
			unit.script = next.script;
		else if (unit.script == digit_script && next.script == latin_script)
			unit.script = latin_script;
	}
}

}

TextItems divide_text(std::u16string_view text, const TextItemSettings *settings)
{
	TextItems made;
	auto units = read_units(text);
	join_marks(units);
	if (settings && settings->national_digits)
		substitute_digits(units, text, *settings);
	made.ordered = settings && needs_order(units, *settings);
	if (made.ordered) {
		find_embeddings(units, *settings);
		find_parts(units, *settings);
		join_numbers(units);
		pair_brackets(units, *settings);
		resolve_directions(units, *settings);
		find_levels(units);
		join_blanks(units);
	} else {
		order_by_script(units);
	}
	if (settings && settings->merge_neutrals)
		merge_neutrals(units);
	for (size_t i = 0; i < units.size(); ++i) {
		const TextItem item{i, units[i].script, units[i].level, units[i].right, units[i].layout, made.ordered && units[i].told};
		const bool inside = i && text[i] >= 0xdc00 && text[i] < 0xe000 && text[i - 1] >= 0xd800 && text[i - 1] < 0xdc00;
		if (made.items.empty() || (item.script == control_script && !inside) || !made.items.back().same_run(item))
			made.items.push_back(item);
	}
	return made;
}

bool has_digits(uint16_t language)
{
	return digits_of_language(language).has_value();
}

std::vector<int32_t> visual_order(std::span<const uint8_t> levels)
{
	std::vector<int32_t> order(levels.size());
	for (size_t i = 0; i < order.size(); ++i)
		order[i] = int32_t(i);
	const uint8_t highest = levels.empty() ? 0 : *std::max_element(levels.begin(), levels.end());
	for (uint8_t level = highest; level; --level)
		for (size_t first = 0; first < levels.size(); ++first) {
			if (levels[first] < level)
				continue;
			size_t end = first;
			while (end < levels.size() && levels[end] >= level)
				++end;
			std::reverse(order.begin() + ptrdiff_t(first), order.begin() + ptrdiff_t(end));
			first = end;
		}
	return order;
}

}
