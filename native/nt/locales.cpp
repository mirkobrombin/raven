#include "locales.h"

#include "registry.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <unordered_map>

namespace raven {

// The fields of a locale in the order of record_kinds, with tabs between them.
struct LocaleRecord {
	uint32_t id;
	const char *fields;
};

namespace {

#include "locale_names.inc"
// Every other locale identifier Windows defines, with the name it gives it; the list above wins where both name one.
#include "locale_identifiers.inc"
#include "locale_records.inc"

constexpr uint32_t invariant_id = 0x7f, en_us = 0x409;
// The kinds of record_kinds that are no LCTYPE: month names as they are written inside a date.
constexpr uint32_t genitive_months = 0x2000, genitive_short_months = 0x2010, era = 0x2020, calendar_name = 0x2021;

const LocaleRecord *record_of(uint32_t id)
{
	const auto found = std::lower_bound(std::begin(locale_records), std::end(locale_records), id, [](const LocaleRecord &record, uint32_t wanted) { return record.id < wanted; });
	return found != std::end(locale_records) && found->id == id ? found : nullptr;
}

// The fields of a record, taken apart the first time any is asked for.
const std::vector<std::u16string> &fields_of(const LocaleRecord *record)
{
	static std::mutex guard;
	static std::unordered_map<const LocaleRecord *, std::unique_ptr<std::vector<std::u16string>>> known;
	const std::lock_guard lock(guard);
	auto &fields = known[record];
	if (!fields) {
		fields = std::make_unique<std::vector<std::u16string>>(1);
		for (const char16_t character : from_utf8(record->fields))
			if (character == u'\t')
				fields->emplace_back();
			else
				fields->back().push_back(character);
	}
	return *fields;
}

std::optional<std::u16string> field(const LocaleRecord *record, uint32_t kind)
{
	static const std::unordered_map<uint32_t, size_t> places = [] {
		std::unordered_map<uint32_t, size_t> made;
		for (size_t index = 0; index < std::size(record_kinds); ++index)
			made.emplace(record_kinds[index], index);
		return made;
	}();
	const auto place = places.find(kind);
	if (place == places.end())
		return std::nullopt;
	return fields_of(record).at(place->second);
}

template <typename Function>
void each_name(Function function)
{
	for (const auto &list : {std::span<const std::pair<std::u16string_view, uint32_t>>(known_locales), std::span<const std::pair<std::u16string_view, uint32_t>>(generated_locales)})
		for (const auto &[name, id] : list)
			if (!function(name, id))
				return;
}
