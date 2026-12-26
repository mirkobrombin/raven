// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace raven {

// The rules of one language on top of the common order.
struct SortingLanguage {
	uint8_t rules = 0xff;
	// Diacritics are compared from the end of the text.
	bool backwards = false;
};

// By the locale's name, with the name of a sort order of its own if it has one: de-DE_phoneb.
SortingLanguage sorting_language(std::u16string_view locale);

// Whether the comparison flags may be given together.
bool sorting_flags_agree(uint32_t flags);
// The bytes that a text is sorted by under comparison flags, as LCMAP_SORTKEY gives them.
std::vector<uint8_t> sort_key(std::u16string_view text, uint32_t flags, SortingLanguage language = {});
// Below, at or above zero as the keys of the two texts are.
int compare_sorted(std::u16string_view left, std::u16string_view right, uint32_t flags, SortingLanguage language = {});

// A text to look for in others as the comparison flags make them the same.
class SortedValue {
public:
	SortedValue(std::u16string_view value, uint32_t flags, SortingLanguage language);
	// How many units at the beginning of a text are the value, with the marks that belong to them; nothing if it begins with something else.
	std::optional<size_t> beginning(std::u16string_view text) const;

private:
	size_t length;
	uint32_t flags;
	SortingLanguage language;
	std::vector<uint8_t> key;
	size_t primary;
};

}
