// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "text_data.h"

#include <algorithm>
#include <tuple>

namespace raven {

namespace {

struct ScriptRange {
	uint32_t first, last;
	uint16_t script;
};

struct DirectionRange {
	uint32_t first, last;
	TextDirection direction;
};

struct CharacterPair {
	char16_t character, other;
};

struct MarkedLetter {
	char16_t letter, mark, together;
};

#include "text_scripts.inc"
#include "../upstream/unicode/directions.inc"

template <class Range> const Range *range_of(std::span<const Range> ranges, char32_t character)
{
	const auto found = std::upper_bound(ranges.begin(), ranges.end(), character, [](char32_t value, const Range &range) { return value < range.first; });
	return found != ranges.begin() && character <= (found - 1)->last ? &*(found - 1) : nullptr;
}

}

std::span<const TextScript> text_scripts()
{
	return scripts;
}

uint16_t text_script_of(char32_t character)
{
	const auto *range = range_of<ScriptRange>(script_ranges, character);
	return range ? range->script : uint16_t(0);
}

TextDirection text_direction_of(char32_t character)
{
	const auto *range = range_of<DirectionRange>(direction_ranges, character);
	return range ? range->direction : TextDirection::neutral;
}

TextCharacter text_character(std::u16string_view text, size_t at)
{
	const char16_t first = text[at];
	if (first >= 0xd800 && first < 0xdc00 && at + 1 < text.size() && text[at + 1] >= 0xdc00 && text[at + 1] < 0xe000)
		return {0x10000 + ((char32_t(first) - 0xd800) << 10) + (text[at + 1] - 0xdc00), 2};
	return {first, 1};
}

char32_t mirrored_character(char32_t character)
{
	const auto found = std::lower_bound(std::begin(mirrored_characters), std::end(mirrored_characters), character,
		[](const CharacterPair &pair, char32_t value) { return pair.character < value; });
	return found != std::end(mirrored_characters) && found->character == character ? found->other : character;
}

// The brackets that turn round, and of them those that open: every other one but for the pairs with a sign between them.
char32_t paired_bracket(char32_t character)
{
	static constexpr ScriptRange brackets[] = {{0x28, 0x29, 1}, {0x5b, 0x5b, 1}, {0x5d, 0x5d, 1}, {0x7b, 0x7b, 1}, {0x7d, 0x7d, 1}, {0xf3a, 0xf3d, 1},
		{0x169b, 0x169c, 1}, {0x2045, 0x2046, 1}, {0x207d, 0x207e, 1}, {0x208d, 0x208e, 1}, {0x2308, 0x230b, 1}, {0x2329, 0x232a, 1}, {0x2768, 0x2775, 1},
		{0x27c5, 0x27c6, 1}, {0x27e6, 0x27ef, 1}, {0x2983, 0x2998, 1}, {0x29d8, 0x29db, 1}, {0x29fc, 0x29fd, 1}, {0x2e22, 0x2e29, 1}, {0x2e55, 0x2e5c, 1},
		{0x3008, 0x3011, 1}, {0x3014, 0x301b, 1}, {0xfe59, 0xfe5e, 1}, {0xff08, 0xff09, 1}, {0xff3b, 0xff3b, 1}, {0xff3d, 0xff3d, 1}, {0xff5b, 0xff5b, 1},
		{0xff5d, 0xff5d, 1}, {0xff5f, 0xff60, 1}, {0xff62, 0xff63, 1}};
	if (!range_of<ScriptRange>(brackets, character))
		return 0;
	const auto other = mirrored_character(character);
	return other == character ? 0 : other;
}

bool opens_pair(char32_t character)
{
	return (character == 0x298f || character < paired_bracket(character)) && character != 0x298e;
}

const LetterForms *letter_forms_of(char16_t letter)
{
	const auto found = std::lower_bound(std::begin(letter_forms), std::end(letter_forms), letter,
		[](const LetterForms &forms, char16_t value) { return forms.letter < value; });
	return found != std::end(letter_forms) && found->letter == letter ? &*found : nullptr;
}

const JoinedLetters *joined_letters_of(char16_t first, char16_t second)
{
	const auto found = std::find_if(std::begin(joined_letters), std::end(joined_letters),
		[&](const JoinedLetters &letters) { return letters.first == first && letters.second == second; });
	return found == std::end(joined_letters) ? nullptr : &*found;
}

char16_t marked_letter(char16_t letter, char16_t mark)
{
	const auto found = std::find_if(std::begin(marked_letters), std::end(marked_letters),
		[&](const MarkedLetter &one) { return one.letter == letter && one.mark == mark; });
	return found == std::end(marked_letters) ? u'\0' : found->together;
}

const BreakKind &break_kind_of(char32_t character)
{
	const auto *range = range_of<ScriptRange>(break_ranges, character);
	return break_kinds[range ? range->script : 0];
}

bool complex_character(char16_t character)
{
	return range_of<ScriptRange>(complex_ranges, character);
}

bool neutral_character(char16_t character)
{
	return range_of<ScriptRange>(neutral_ranges, character);
}

}
