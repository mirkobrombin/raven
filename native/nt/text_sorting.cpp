// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "nt/text_sorting.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <span>

namespace raven {

namespace {

struct Element {
	uint16_t primary;
	uint8_t mark, cased;
};

struct PlainRun {
	uint16_t first, count, rank, step;
	uint8_t ideograph, mark, cased, kana;
};

struct CompoundUnit {
	uint16_t unit, elements;
	uint8_t count, kana;
};

struct MarkRun {
	uint16_t first, count, value, step;
};

struct Punctuation {
	uint16_t unit;
	uint8_t weight, mark, cased;
};

enum class RuleKind : uint8_t { letters, punctuation, mark, nothing };

struct LanguageRule {
	uint8_t language, kind, count;
	char16_t units[4];
	uint16_t elements;
	uint8_t element_count;
};

struct LanguageName {
	std::u16string_view name;
	uint8_t rules;
	bool backwards;
};

#include "nt/text_sorting.inc"

enum : uint32_t {
	ignore_case = 0x1,
	ignore_marks = 0x2,
	ignore_symbols = 0x4,
	digits_as_numbers = 0x8,
	linguistic_ignore_case = 0x10,
	linguistic_ignore_marks = 0x20,
	punctuation_as_symbols = 0x1000,
	ignore_kana = 0x10000,
	ignore_width = 0x20000,
};

// The kinds of kana: a letter written small, katakana, half width.
enum : uint8_t { kana_small = 1, kana_katakana = 2, kana_half = 4, kana_letter = 8 };

constexpr uint16_t empty_weight = 0xffff, ideograph_weight = 0xfdff;
constexpr uint8_t plain_weight = 2;

enum class UnitKind : uint8_t { nothing, letter, ideograph, letters, mark, punctuation, repeat, private_use, jamo };

struct Unit {
	UnitKind kind = UnitKind::nothing;
	uint8_t kana = 0;
	// The place of the elements of several letters, or what the only one weighs.
	uint16_t value = 0;
	uint8_t mark = plain_weight, cased = plain_weight;
	uint8_t count = 1;
	// The value of a digit, or ff.
	uint8_t digit = 0xff;
};

// Weights count in two bytes that both begin at 2.
constexpr uint16_t weight_of_rank(uint32_t rank)
{
	const uint32_t above = rank - 2;
	return uint16_t((above / 254) << 8 | (above % 254 + 2));
}
