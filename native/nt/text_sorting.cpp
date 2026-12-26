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

constexpr bool is_lead(char16_t unit)
{
	return (unit >= 0x1100 && unit <= 0x115f) || (unit >= 0xa960 && unit <= 0xa97c);
}

constexpr bool is_vowel(char16_t unit)
{
	return (unit >= 0x1160 && unit <= 0x11a7) || (unit >= 0xd7b0 && unit <= 0xd7c6);
}

constexpr bool is_trail(char16_t unit)
{
	return (unit >= 0x11a8 && unit <= 0x11ff) || (unit >= 0xd7cb && unit <= 0xd7fb);
}

class UnitTable {
public:
	UnitTable()
	{
		for (const PlainRun &run : plain_runs)
			for (uint32_t at = 0; at < run.count; ++at) {
				Unit &unit = units[run.first + at];
				unit.kind = run.ideograph ? UnitKind::ideograph : UnitKind::letter;
				unit.value = weight_of_rank(uint32_t(run.rank + at * int16_t(run.step)));
				unit.mark = run.mark;
				unit.cased = run.cased;
				unit.kana = run.kana;
			}
		for (const CompoundUnit &several : compound_units) {
			Unit &unit = units[several.unit];
			unit.kind = is_lead(several.unit) || is_vowel(several.unit) || is_trail(several.unit) ? UnitKind::jamo : UnitKind::letters;
			unit.value = several.elements;
			unit.count = several.count;
			unit.kana = several.kana;
		}
		for (const MarkRun &run : mark_runs)
			for (uint32_t at = 0; at < run.count; ++at) {
				units[run.first + at].kind = UnitKind::mark;
				units[run.first + at].mark = uint8_t(run.value + at * run.step);
			}
		for (const Punctuation &sign : punctuation) {
			Unit &unit = units[sign.unit];
			unit.kind = UnitKind::punctuation;
			unit.value = sign.weight;
			unit.mark = sign.mark;
			unit.cased = sign.cased;
		}
		for (const auto &[unit, mark] : repeats) {
			units[unit].kind = UnitKind::repeat;
			units[unit].mark = uint8_t(mark);
		}
		for (const MarkRun &run : digit_runs)
			for (uint32_t at = 0; at < run.count; ++at)
				units[run.first + at].digit = uint8_t(run.value + at * run.step);
		for (uint32_t unit = 0xe000; unit <= 0xf8ff; ++unit)
			units[unit].kind = UnitKind::private_use;
	}

	const Unit &operator[](char16_t unit) const
	{
		return units[unit];
	}

private:
	std::array<Unit, 65536> units;
};

const UnitTable &unit_table()
{
	static const auto table = std::make_unique<UnitTable>();
	return *table;
}

// The longest rule of the language that the text begins with.
const LanguageRule *find_rule(std::u16string_view text, uint8_t language)
{
	const auto before = [](const LanguageRule &rule, std::pair<uint8_t, char16_t> wanted) { return std::pair(rule.language, rule.units[0]) < wanted; };
	const LanguageRule *best = nullptr;
	for (auto rule = std::lower_bound(std::begin(language_rules), std::end(language_rules), std::pair(language, text[0]), before);
		rule != std::end(language_rules) && rule->language == language && rule->units[0] == text[0]; ++rule)
		if ((!best || rule->count > best->count) && text.substr(0, rule->count) == std::u16string_view(rule->units, rule->count))
			best = rule;
	return best;
}

// The scripts whose letters have case and diacritics in the linguistic sense.
constexpr bool has_linguistic_case(uint8_t script)
{
	return (script >= 0x0d && script < 0x22) || script == 0x29 || script == 1;
}

constexpr bool has_linguistic_marks(uint8_t script)
{
	return (script >= 0x0d && script < 0x28) || script == 0x29 || script == 1;
}

class KeyMaker {
public:
	KeyMaker(uint32_t flags, SortingLanguage language) : flags(flags), language(language) {}

	void add(std::u16string_view text)
	{
		for (size_t at = 0; at < text.size();)
			at += add_next(text.substr(at));
	}

	// Adds what the text begins with and tells how many units that is.
	size_t add_next(std::u16string_view text)
	{
		if (language.rules != 0xff)
			if (const LanguageRule *rule = find_rule(text, language.rules)) {
				add_rule(*rule);
				return rule->count;
			}
		return add_unit(text);
	}

	const std::vector<uint8_t> &letters() const
	{
		return primary;
	}

	std::vector<uint8_t> finish()
	{
		std::vector<uint8_t> key = std::move(primary);
		key.push_back(1);
		if (!(flags & ignore_marks)) {
			if (language.backwards)
				std::reverse(marks.begin(), marks.end());
			append(key, marks, plain_weight, true);
		}
		key.push_back(1);
		append(key, cases, plain_weight, true);
		key.push_back(1);
		if (!kana.empty())
			append_kana(key);
		key.push_back(1);
		key.insert(key.end(), aside.begin(), aside.end());
		key.push_back(0);
		return key;
	}

private:
	static void append(std::vector<uint8_t> &key, std::vector<uint8_t> &level, uint8_t plain, bool below = false)
	{
		while (!level.empty() && (level.back() == plain || (below && level.back() < plain)))
			level.pop_back();
		key.insert(key.end(), level.begin(), level.end());
	}

	// What tells apart texts that differ only in their kana: small letters, the marks that repeat, hiragana and katakana, and the width.
	void append_kana(std::vector<uint8_t> &key)
	{
		std::vector<uint8_t> level;
		const auto list = [&](uint8_t plain, auto weight_of) {
			level.clear();
			for (const uint8_t each : kana)
				level.push_back(weight_of(each));
			append(key, level, plain);
		};
		if (!(flags & ignore_marks))
			list(0xc6, [](uint8_t each) { return uint8_t(each & kana_small ? 0xc4 : 0xc6); });
		key.push_back(0xff);
		if (!(flags & ignore_marks))
			list(3, [](uint8_t each) { return uint8_t(each >> 4 ? each >> 4 : 3); });
		key.push_back(2);
		list(0xe4, [&](uint8_t each) { return uint8_t(each & kana_katakana || flags & ignore_kana ? 0xc4 : 0xe4); });
		key.push_back(0xff);
		list(0xc5, [&](uint8_t each) { return uint8_t(each & kana_half || flags & ignore_width ? 0xc4 : 0xc5); });
		key.push_back(0xff);
	}

	void put_weight(uint16_t weight)
	{
		primary.push_back(uint8_t(weight >> 8));
		primary.push_back(uint8_t(weight));
	}

	uint8_t cased_weight(uint8_t cased, uint8_t script) const
	{
		if (flags & linguistic_ignore_case && (has_linguistic_case(script) || (script == 3 && (cased & 0xdf) == 7)))
			cased = plain_weight;
		if ((flags & (ignore_case | ignore_width)) == (ignore_case | ignore_width))
			cased = plain_weight;
		else if (flags & ignore_case)
			cased &= uint8_t(~0x18);
		else if (flags & ignore_width)
			cased &= uint8_t(~1);
		if (flags & ignore_kana)
			cased &= uint8_t(~0x20);
		return cased;
	}

	void add_levels(uint8_t mark, uint8_t cased, uint8_t script)
	{
		marks.push_back(flags & linguistic_ignore_marks && has_linguistic_marks(script) ? plain_weight : mark);
		cases.push_back(cased_weight(cased, script));
	}

	void add_element(uint16_t weight, uint8_t mark, uint8_t cased)
	{
		put_weight(weight);
		last = weight;
		last_kind = weight == empty_weight ? Last::none : Last::letter;
		if (weight != empty_weight)
			add_levels(mark, cased, uint8_t(weight >> 8));
	}

	void add_elements(std::span<const Element> several)
	{
		for (const Element &element : several)
			add_element(element.primary, element.mark, element.cased);
		// Nothing repeats what is more than one letter.
		if (several.size() > 1)
			last_kind = Last::none;
	}

	void add_mark(uint8_t mark)
	{
		if (flags & ignore_marks)
			return;
		if (flags & linguistic_ignore_marks)
			mark = plain_weight;
		if (marks.empty())
			marks.push_back(mark);
		else
			marks.back() = uint8_t(marks.back() + mark);
	}

	void add_punctuation(uint8_t weight, uint8_t mark, uint8_t cased)
	{
		last = uint16_t(0x600 | weight);
		last_kind = Last::letter;
		if (flags & ignore_symbols)
			return;
		if (flags & punctuation_as_symbols) {
			add_element(last, mark, cased);
			return;
		}
		if (flags & linguistic_ignore_marks)
			mark = plain_weight;
		if (flags & linguistic_ignore_case)
			cased = plain_weight;
		if (flags & ignore_case)
			cased &= uint8_t(~0x18);
		if (flags & ignore_width)
			cased &= uint8_t(~1);
		const uint16_t place = uint16_t(0xffff - primary.size() / 2);
		aside.insert(aside.end(), {uint8_t(place >> 8), uint8_t(place), weight, uint8_t(mark << 3 | cased)});
	}

	void add_repeat(char16_t unit, uint8_t mark)
	{
		const bool prolonged = unit == 0x30fc || unit == 0xff70;
		if (flags & linguistic_ignore_marks)
			mark = plain_weight;
		switch (last_kind) {
		case Last::none:
			add_element(empty_weight, plain_weight, plain_weight);
			return;
		case Last::ideograph:
			// Weights of 5 and one byte of the ideograph's own.
			primary.insert(primary.end(), {5, uint8_t(last >> 8)});
			add_levels(mark, plain_weight, 5);
			last = uint16_t(0x500 | last >> 8);
			last_kind = Last::letter;
			return;
		case Last::private_use:
			primary.insert(primary.end(), {uint8_t(private_weight >> 16), uint8_t(private_weight >> 8), uint8_t(private_weight)});
			return;
		case Last::letter:
			break;
		}
		if (last >> 8 == 0x22 && !kana.empty()) {
			const uint8_t kept = kana.back() & (kana_small | kana_katakana);
			add_element(prolonged ? vowel_of(last) : last, mark, plain_weight);
			kana.push_back(uint8_t(kept | (unit == 0xff70 ? kana_half : 0) | (prolonged ? 0x50 : 0x40)));
			return;
		}
		add_element(last, mark, plain_weight);
	}

	// The vowel that a kana ends with, which the mark for a long one draws out.
	static uint16_t vowel_of(uint16_t weight)
	{
		static const std::vector<std::pair<uint16_t, uint16_t>> vowels = [] {
			// By rows of the table of sounds, the letters each vowel ends.
			static constexpr std::u16string_view rows[]{u"\u30a2\u30ab\u30b5\u30bf\u30ca\u30cf\u30de\u30e4\u30e9\u30ef", u"\u30a4\u30ad\u30b7\u30c1\u30cb\u30d2\u30df\u30ea\u30f0",
				u"\u30a6\u30af\u30b9\u30c4\u30cc\u30d5\u30e0\u30e6\u30eb", u"\u30a8\u30b1\u30bb\u30c6\u30cd\u30d8\u30e1\u30ec\u30f1",
				u"\u30aa\u30b3\u30bd\u30c8\u30ce\u30db\u30e2\u30e8\u30ed\u30f2"};
			std::vector<std::pair<uint16_t, uint16_t>> result;
			for (const auto &row : rows)
				for (const char16_t letter : row)
					result.emplace_back(unit_table()[letter].value, unit_table()[row[0]].value);
			std::sort(result.begin(), result.end());
			return result;
		}();
		const auto found = std::lower_bound(vowels.begin(), vowels.end(), std::pair<uint16_t, uint16_t>(weight, 0));
		return found != vowels.end() && found->first == weight ? found->second : weight;
	}

	void add_rule(const LanguageRule &rule)
	{
		const std::span<const Element> own(elements + rule.elements, rule.element_count);
		switch (RuleKind(rule.kind)) {
		case RuleKind::letters:
			if (flags & ignore_symbols && own.size() == 1 && is_symbol(uint8_t(own[0].primary >> 8)))
				break;
			add_elements(own);
			break;
		case RuleKind::punctuation:
			add_punctuation(uint8_t(own[0].primary), own[0].mark, own[0].cased);
			break;
		case RuleKind::mark:
			add_mark(own[0].mark);
			break;
		case RuleKind::nothing:
			break;
		}
	}

	static constexpr bool is_symbol(uint8_t script)
	{
		return script >= 7 && script <= 0xc;
	}

	size_t add_unit(std::u16string_view text)
	{
		const Unit &unit = unit_table()[text[0]];
		if (unit.digit != 0xff && flags & digits_as_numbers)
			return add_number(text);
		switch (unit.kind) {
		case UnitKind::nothing:
			break;
		case UnitKind::letter:
			if (flags & ignore_symbols && is_symbol(uint8_t(unit.value >> 8))) {
				last = unit.value;
				last_kind = Last::letter;
				break;
			}
			add_element(unit.value, unit.mark, unit.cased);
			if (unit.kana)
				kana.push_back(unit.kana & 7);
			break;
		case UnitKind::ideograph:
			put_weight(ideograph_weight);
			put_weight(unit.value);
			add_levels(unit.mark, unit.cased, ideograph_weight >> 8);
			last = unit.value;
			last_kind = Last::ideograph;
			break;
		case UnitKind::letters:
			add_elements({elements + unit.value, unit.count});
			if (unit.kana)
				kana.push_back(unit.kana & 7);
			break;
		case UnitKind::mark:
			add_mark(unit.mark);
			break;
		case UnitKind::punctuation:
			add_punctuation(uint8_t(unit.value), unit.mark, unit.cased);
			break;
		case UnitKind::repeat:
			add_repeat(text[0], unit.mark);
			break;
		case UnitKind::private_use: {
			// Three bytes, of which the last has only four values; neither diacritic nor case.
			const uint32_t place = text[0] - 0xe000U;
			private_weight = (0xa9 + place / 1016) << 16 | (place / 4 % 254 + 2) << 8 | (2 + 65 * (place % 4));
			primary.insert(primary.end(), {uint8_t(private_weight >> 16), uint8_t(private_weight >> 8), uint8_t(private_weight)});
			last_kind = Last::private_use;
			break;
		}
		case UnitKind::jamo:
			return add_jamo(text);
		}
		return 1;
	}

	// Digits of one kind that follow each other are a number: how many there are, two in a byte, and the zeros before them.
	size_t add_number(std::u16string_view text)
	{
		const UnitTable &table = unit_table();
		const Unit &first = table[text[0]];
		size_t count = 0, zeros = 0;
		std::vector<uint8_t> digits;
		for (; count < text.size() && count < 19; ++count) {
			const Unit &unit = table[text[count]];
			if (unit.digit == 0xff || unit.mark != first.mark || unit.cased != first.cased)
				break;
			if (unit.digit || !digits.empty())
				digits.push_back(unit.digit);
			else
				++zeros;
		}
		primary.insert(primary.end(), {0x0d, 2, uint8_t(2 + digits.size())});
		if (digits.size() % 2)
			digits.insert(digits.begin(), 0);
		for (size_t at = 0; at < digits.size(); at += 2)
			primary.push_back(uint8_t((digits[at] + 2) << 4 | (digits[at + 1] + 2)));
		primary.push_back(uint8_t(0xfe - zeros));
		add_levels(first.mark, first.cased, 0x0d);
		last = table[text[count - 1]].value;
		last_kind = Last::letter;
		return count;
	}

	// The parts of a Hangul syllable. Those that a syllable of today is written with stay apart; the others are one syllable, which comes after
	// the last of today's that has no later part.
	size_t add_jamo(std::u16string_view text)
	{
		const UnitTable &table = unit_table();
		const auto element = [&](char16_t unit, size_t at) { return elements[table[unit].value + at]; };
		const auto part = [&](char16_t unit, size_t at) { return uint8_t(element(unit, at).primary); };
		const char16_t lead = is_lead(text[0]) ? text[0] : 0;
		size_t count = lead ? 1 : 0;
		char16_t vowel = 0, trail = 0;
		if (!is_trail(text[0])) {
			if (count < text.size() && is_vowel(text[count]))
				vowel = text[count++];
			if (count < text.size() && is_trail(text[count]))
				trail = text[count++];
		} else {
			trail = text[0];
			count = 1;
		}
		const bool lead_of_today = lead >= 0x1100 && lead <= 0x1112;
		if (lead_of_today && vowel >= 0x1161 && vowel <= 0x1175 && (!trail || (trail >= 0x11a8 && trail <= 0x11c2))) {
			vowel = trail = 0;
			count = 1;
		}
		std::array<uint16_t, 4> weights;
		for (size_t at = 0; at < 4; ++at)
			weights[at] = element(text[0], at).primary;
		if (lead && lead != 0x115f && (vowel > 0x1160 || trail)) {
			if (vowel > 0x1160) {
				const uint8_t kind = weights[1] & 0x7f;
				weights[0] = syllable_before({kind, part(vowel, 2), trail ? part(trail, 3) : uint8_t(2)});
				weights[1] = uint16_t(0xff00 | kind);
			} else if (lead_of_today) {
				++weights[0];
			}
		}
		if (vowel)
			weights[2] = element(vowel, 2).primary;
		if (trail)
			weights[3] = element(trail, 3).primary;
		for (const uint16_t weight : weights)
			add_element(weight, plain_weight, plain_weight);
		last_kind = Last::none;
		return count;
	}

	// The weight of the last syllable of today whose parts come before these.
	static uint16_t syllable_before(std::array<uint8_t, 3> parts)
	{
		static const std::vector<std::pair<std::array<uint8_t, 3>, uint16_t>> syllables = [] {
			const UnitTable &table = unit_table();
			const auto part = [&](uint32_t unit, size_t at) { return uint8_t(elements[table[char16_t(unit)].value + at].primary); };
			std::vector<std::pair<std::array<uint8_t, 3>, uint16_t>> result;
			for (uint32_t at = 0; at < 19 * 21 * 28; ++at)
				result.push_back({{uint8_t(part(0x1100 + at / 588, 1) & 0x7f), part(0x1161 + at / 28 % 21, 2), at % 28 ? part(0x11a7 + at % 28, 3) : uint8_t(2)},
					table[char16_t(0xac00 + at)].value});
			std::sort(result.begin(), result.end());
			return result;
		}();
		const auto next = std::lower_bound(syllables.begin(), syllables.end(), std::pair(parts, uint16_t(0)));
		return next == syllables.begin() ? uint16_t(0xc002) : std::prev(next)->second;
	}

	const uint32_t flags;
	const SortingLanguage language;
	std::vector<uint8_t> primary, marks, cases, kana, aside;
	// What a mark that repeats would repeat.
	enum class Last : uint8_t { none, letter, ideograph, private_use } last_kind = Last::none;
	uint16_t last = 0;
	uint32_t private_weight = 0;
};

}

SortingLanguage sorting_language(std::u16string_view locale)
{
	std::u16string name;
	for (const char16_t unit : locale)
		name.push_back(unit >= u'A' && unit <= u'Z' ? char16_t(unit + 32) : unit);
	while (!name.empty()) {
		for (const LanguageName &known : language_names)
			if (known.name == name)
				return {known.rules, known.backwards};
		const size_t end = name.find_last_of(u"-_");
		name.resize(end == name.npos ? 0 : end);
	}
	return {};
}

bool sorting_flags_agree(uint32_t flags)
{
	return !(flags & ignore_case && flags & linguistic_ignore_case) && !(flags & ignore_marks && flags & linguistic_ignore_marks);
}

std::vector<uint8_t> sort_key(std::u16string_view text, uint32_t flags, SortingLanguage language)
{
	KeyMaker maker(flags, language);
	maker.add(text);
	return maker.finish();
}

int compare_sorted(std::u16string_view left, std::u16string_view right, uint32_t flags, SortingLanguage language)
{
	if (left == right)
		return 0;
	const auto one = sort_key(left, flags, language), other = sort_key(right, flags, language);
	const int order = std::memcmp(one.data(), other.data(), std::min(one.size(), other.size()));
	return order ? (order < 0 ? -1 : 1) : int(one.size() > other.size()) - int(one.size() < other.size());
}

SortedValue::SortedValue(std::u16string_view value, uint32_t flags, SortingLanguage language) : length(value.size()), flags(flags), language(language)
{
	KeyMaker maker(flags, language);
	maker.add(value);
	primary = maker.letters().size();
	key = maker.finish();
}

std::optional<size_t> SortedValue::beginning(std::u16string_view text) const
{
	// A text may write with several units what the value writes with one, or hold some that count for nothing.
	KeyMaker maker(flags, language);
	std::optional<size_t> found;
	size_t at = 0;
	const auto joined = [&] { return at < text.size() && unit_table()[text[at]].kind == UnitKind::mark; };
	while (true) {
		if (maker.letters().size() == primary && !joined() && KeyMaker(maker).finish() == key) {
			if (at >= length)
				return at;
			found = at;
		}
		if (at == text.size() || (found && at >= length))
			return found;
		const size_t before = maker.letters().size();
		at += maker.add_next(text.substr(at));
		const auto &letters = maker.letters();
		if (letters.size() > primary || !std::equal(letters.begin() + before, letters.end(), key.begin() + before))
			return found;
	}
}

}
