// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "text_shapes.h"

#include "nt/text.h"

#include <algorithm>

namespace raven {

namespace {

constexpr char16_t joining_mark = 0x200d, parting_mark = 0x200c, stretch = 0x0640;
constexpr uint16_t undefined_script = 0, arabic_script = 0x1a, first_indic = 0x22, last_indic = 0x35;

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

class Shaper {
public:
	Shaper(std::u16string_view shaped, const TextItem &run, bool mirrored, const HasCharacter &font) : text(shaped), item(run), mirrors(mirrored), has(font)
	{
		for (size_t at = 0; at < text.size();) {
			const auto [code, length] = text_character(text, at);
			characters.push_back({code, at, length});
			at += length;
		}
	}

	std::vector<ShapedGlyph> shape()
	{
		for (size_t i = 0; i < characters.size(); ++i)
			i = place(i);
		return std::move(glyphs);
	}

private:
	// The nearest character before or after one that isn't a mark on a letter.
	const Character *neighbour(size_t i, bool after) const
	{
		while (after ? ++i < characters.size() : i-- > 0)
			if (!mark(characters[i].code))
				return &characters[i];
		return nullptr;
	}

	// A letter's form for display, when the font has it, or when it lacks the letter too and another font draws both.
	char16_t shown_form(char16_t letter, char16_t form) const
	{
		return form && (has(form) || !has(letter)) ? form : letter;
	}

	size_t place(size_t i)
	{
		const auto [code, first, length] = characters[i];
		ShapedGlyph glyph;
		glyph.first = first;
		glyph.count = length;
		glyph.shown = units_of(code);
		const bool arabic = item.script == arabic_script;
		if (mark(code) && !glyphs.empty() && !glyphs.back().hidden && place_mark(char16_t(code), first, length))
			return i;
		// A program that names no script asks for the plain glyph of each character.
		if (item.script != undefined_script && hidden(code)) {
			glyph.shown = u" ";
			glyph.hidden = true;
			glyph.justification = code == joining_mark || code == parting_mark ? justify_none : justify_blank;
		} else if (code == ' ') {
			glyph.justification = arabic ? justify_arabic_blank : justify_blank;
		} else if (code == stretch) {
			glyph.justification = justify_stretch;
		} else if (const auto *forms = code < 0x10000 ? letter_forms_of(char16_t(code)) : nullptr; forms && arabic) {
			const auto *before = neighbour(i, false), *after = neighbour(i, true);
			const bool joined = before && joins_after(before->code) && forms->forms[end];
			if (const auto *pair = after && after == &characters[i] + 1 && after->code < 0x10000 ?
					joined_letters_of(char16_t(code), char16_t(after->code)) : nullptr;
				pair && (has(pair->alone) || !has(char16_t(code)))) {
				glyph.shown = std::u16string(1, joined ? pair->end : pair->alone);
				glyph.count += after->length;
				glyph.justification = joined ? justify_arabic : justify_none;
				glyphs.push_back(std::move(glyph));
				return i + 1;
			}
			const bool goes_on = after && joins_before(after->code) && forms->forms[start];
			const Form form = joined ? goes_on ? middle : end : goes_on ? start : alone;
			if (form != alone)
				glyph.shown = std::u16string(1, shown_form(char16_t(code), forms->forms[form]));
			glyph.justification = arabic_justification(char16_t(code), form);
		} else if (item.right && mirrors) {
			glyph.shown = units_of(mirrored_character(code));
		}
		glyphs.push_back(std::move(glyph));
		return i;
	}

	// Puts a mark on the letter before it: in one character when the font has that, or else as a glyph over it.
	bool place_mark(char16_t code, size_t first, size_t length)
	{
		auto &base = glyphs.back();
		if (!base.mark && base.shown.size() == 1) {
			char16_t together = marked_letter(base.shown[0], code);
			if (!together)
				together = composed_character(base.shown[0], code);
			if (together && has(together)) {
				if (together >= 0xfb1d && together <= 0xfb4f)
					base.justification = justify_none;
				base.shown = std::u16string(1, together);
				base.count += length;
				return true;
			}
		}
		// The characters of a cluster all belong to its first glyph.
		for (auto glyph = glyphs.rbegin(); glyph != glyphs.rend(); ++glyph)
			if (glyph->starts) {
				glyph->count = first + length - glyph->first;
				break;
			}
		ShapedGlyph glyph;
		glyph.shown = std::u16string(1, code);
		glyph.first = first;
		glyph.justification = justify_none;
		glyph.starts = false;
		glyph.mark = true;
		glyphs.push_back(std::move(glyph));
		return true;
	}

	std::u16string_view text;
	TextItem item;
	bool mirrors;
	const HasCharacter &has;
	std::vector<Character> characters;
	std::vector<ShapedGlyph> glyphs;
};

// The sign that takes a consonant's vowel away and joins it to the next one, in the scripts from Devanagari to Malayalam.
bool vowel_killer(char32_t code)
{
	return code >= 0x0900 && code < 0x0d80 && code != 0x0bcd && (code & 0x7f) == 0x4d;
}

// The points of Hebrew, the vowels of Thaana and the signs of Khmer: places of their own alone, none on a letter.
bool rests_on_letter(char32_t code)
{
	return (code >= 0x07a6 && code <= 0x07b0) || (code >= 0x17b4 && code <= 0x17d1) ||
		(code >= 0x0591 && code <= 0x05c7 && text_direction_of(code) == TextDirection::mark);
}

bool written_from_right(std::u16string_view text)
{
	return std::any_of(text.begin(), text.end(), [](char16_t unit) {
		const auto direction = text_direction_of(unit);
		return (direction == TextDirection::right || direction == TextDirection::arabic) && unit != 0x200f && unit != 0x061c;
	});
}

}

std::vector<ShapedGlyph> shape_text(std::u16string_view text, const TextItem &item, bool mirrors, const HasCharacter &has)
{
	return Shaper(text, item, mirrors, has).shape();
}

std::vector<uint8_t> text_breaks(std::u16string_view text, uint16_t script)
{
	std::vector<uint8_t> breaks(text.size());
	const BreakKind *before = nullptr;
	char32_t previous = 0;
	uint8_t last = 0;
	for (size_t i = 0; i < text.size();) {
		const auto [code, length] = text_character(text, i);
		const auto &kind = break_kind_of(code);
		const bool blank_before = before && (before->alone & BreakKind::blank), depends = !(kind.alone & BreakKind::stop) || (kind.alone & BreakKind::invalid);
		const bool indic = script >= first_indic && script <= last_indic;
		uint8_t now = kind.follows;
		if (!before)
			now = i + length < text.size() ? kind.begins : kind.alone;
		else if (blank_before)
			now = kind.after_blank;
		else if (rests_on_letter(code))
			now = 0;
		else if (depends)
			// A mark that belongs to nothing stays so; on a letter it is no place for the caret.
			now = (last & BreakKind::invalid) && (before->alone & BreakKind::invalid) ? kind.follows : 0;
		else if (indic && (vowel_killer(previous) || (code == 0x200c && !(last & BreakKind::stop))))
			now = 0;
		else if (before->ends_line && !(kind.alone & BreakKind::blank))
			now = BreakKind::soft_break | BreakKind::stop | BreakKind::word;
		else if (previous >= 0x1780 && previous <= 0x17ff && (kind.alone & BreakKind::blank))
			// Khmer words end without a blank, so a line may end before one too.
			now |= BreakKind::soft_break;
		else if (code < 0x2e80 && (now & BreakKind::soft_break) && before->follows == BreakKind::stop && kind.begins == BreakKind::stop && !kind.ends_line)
			// A sign of money or percent stays with its number.
			now = BreakKind::stop;
		breaks[i] = now;
		last = now;
		before = &kind;
		previous = code;
		i += length;
	}
	return breaks;
}

std::vector<uint8_t> line_breaks(std::u16string_view text, const TextItemSettings &settings)
{
	const auto divided = divide_text(text, &settings);
	const auto &items = divided.items;
	const auto part = [&](size_t i) { return text.substr(items[i].first, (i + 1 < items.size() ? items[i + 1].first : text.size()) - items[i].first); };
	const auto astral = [](std::u16string_view one, size_t at) { return at < one.size() && one[at] >= 0xd800 && one[at] < 0xe000; };
	std::vector<uint8_t> all;
	for (size_t i = 0; i < items.size(); ++i) {
		const auto own = part(i);
		auto breaks = text_breaks(own, items[i].script);
		if (i && (breaks[0] & BreakKind::stop) && !(breaks[0] & BreakKind::blank) && own[0] != u'\r' && own[0] != u'\n') {
			const auto before = part(i - 1);
			const char16_t last = before.back();
			const bool turns = items[i].right != items[i - 1].right && (written_from_right(own) || written_from_right(before));
			const bool hangul = std::any_of(before.begin(), before.end(), [](char16_t unit) { return unit >= 0xac00 && unit <= 0xd7a3; });
			// A word begins behind a tab, a line's end, or a blank of a run of the same direction, and at every ideograph or pair of halves.
			if (last == u'\t' || last == u'\n' || ((break_kind_of(last).alone & BreakKind::blank) && !turns && !hangul) ||
				(own[0] >= 0x2e80 && (break_kind_of(own[0]).follows & BreakKind::soft_break)) || (astral(own, 0) && own.size() > 1) || (astral(before, before.size() - 1) && last >= 0xdc00))
				breaks[0] |= BreakKind::soft_break | BreakKind::word;
		}
		all.insert(all.end(), breaks.begin(), breaks.end());
	}
	return all;
}

VisualText visual_text(std::u16string_view text, const TextItemSettings &settings, const HasCharacter &has)
{
	VisualText seen;
	const auto divided = divide_text(text, &settings);
	const auto &items = divided.items;
	const auto end_of = [&](size_t i) { return i + 1 < items.size() ? items[i + 1].first : text.size(); };
	std::vector<uint8_t> levels;
	for (size_t i = 0; i < items.size(); ++i) {
		levels.push_back(items[i].level);
		seen.levels.insert(seen.levels.end(), end_of(i) - items[i].first, items[i].level);
	}
	for (const auto index : visual_order(levels)) {
		const auto &item = items[size_t(index)];
		auto glyphs = shape_text(text.substr(item.first, end_of(size_t(index)) - item.first), item, true, has);
		for (auto &glyph : glyphs)
			glyph.first += item.first;
		if (item.right)
			std::reverse(glyphs.begin(), glyphs.end());
		std::move(glyphs.begin(), glyphs.end(), std::back_inserter(seen.glyphs));
	}
	return seen;
}

bool needs_visual_order(std::u16string_view text)
{
	return std::any_of(text.begin(), text.end(), [](char16_t unit) {
		// Hebrew to Arabic with its later blocks, the marks that change the direction, and the right-to-left planes' leading halves.
		if (!((unit >= 0x0590 && unit <= 0x08ff) || (unit >= 0x200e && unit <= 0x202e) || (unit >= 0xfb1d && unit <= 0xfefc) || (unit >= 0xd802 && unit <= 0xd803) || unit == 0xd83a || unit == 0xd83b))
			return false;
		if (unit >= 0xd800 && unit < 0xe000)
			return true;
		const auto direction = text_direction_of(unit);
		return direction == TextDirection::right || direction == TextDirection::arabic || direction == TextDirection::arabic_number ||
			direction >= TextDirection::left_embedding;
	});
}

}
