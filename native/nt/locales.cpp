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

// The region a language alone stands for: the one said here, the first of its numbers, or the first in the list.
const LocaleRecord *spoken_in(std::u16string_view name, uint32_t id)
{
	static constexpr std::pair<std::u16string_view, uint32_t> chosen[] = {{u"zh", 0x804}, {u"zh-Hans", 0x804}, {u"zh-Hant", 0xc04}, {u"es", 0xc0a}, {u"no", 0x414},
		{u"nb", 0x414}, {u"nn", 0x814}, {u"sr", 0x241a}, {u"sr-Latn", 0x241a}, {u"sr-Cyrl", 0x281a}, {u"bs", 0x141a}, {u"ga", 0x83c}, {u"pa", 0x446},
		{u"dsb", 0x82e}, {u"smn", 0x243b}, {u"uz", 0x443}, {u"az", 0x42c}, {u"mn", 0x450}, {u"tg", 0x428}, {u"ha", 0x468}};
	for (const auto &[language, region] : chosen)
		if (equal_fold(language, name))
			return record_of(region);
	const auto speaks = [name](const LocaleRecord *record) {
		const auto full = field(record, 0x5c).value_or(u"");
		return full.size() > name.size() && full[name.size()] == u'-' && equal_fold(std::u16string_view(full).substr(0, name.size()), name);
	};
	if (const auto *first = record_of(0x400 | (id & 0x3ff)); first && speaks(first))
		return first;
	const auto found = std::find_if(std::begin(locale_records), std::end(locale_records), [&](const auto &record) { return speaks(&record); });
	return found == std::end(locale_records) ? nullptr : found;
}

// A language without a region has no sublanguage, or one of those beyond the regions.
bool is_neutral(uint32_t id) { return !(id & 0xfc00) || (id >> 10 & 0x3f) >= 0x19; }

std::optional<Locale> locale_of(std::u16string_view name, uint32_t id)
{
	const bool neutral = is_neutral(id);
	const auto *record = neutral ? spoken_in(name, id) : record_of(id);
	// A locale without data of its own says what US English says, under its name.
	return Locale{id, std::u16string(name), record ? record : record_of(en_us), neutral};
}

// ---- the locales of the host ----

std::string first_of(std::initializer_list<const char *> variables)
{
	for (const char *variable : variables)
		if (const char *value = std::getenv(variable); value && *value)
			return value;
	return {};
}

// "sr_RS.UTF-8@latin": a language, a region, an encoding of no interest and a variant that may name the script.
Locale locale_of_host(const std::string &value)
{
	const Locale fallback = *locale_of(u"en-US", en_us);
	const auto end = value.find_first_of(".@");
	const auto place = value.substr(0, end), variant = value.find('@') == value.npos ? std::string() : value.substr(value.find('@') + 1);
	if (place.empty() || place == "C" || place == "POSIX")
		return fallback;
	const auto line = place.find('_');
	auto language = from_utf8(place.substr(0, line));
	const auto region = line == place.npos ? std::u16string() : from_utf8(place.substr(line + 1));
	if (language == u"no")
		language = u"nb";
	if (language == u"iw")
		language = u"he";
	if (region.empty())
		return find_locale(language).value_or(fallback);
	for (const auto *script : {variant == "latin" ? u"-Latn" : variant == "cyrillic" ? u"-Cyrl" : variant == "devanagari" ? u"-Deva" : u"", u"", u"-Latn", u"-Cyrl", u"-Arab"})
		if (const auto found = find_locale(language + script + u'-' + region); found && record_of(found->id))
			// Serbia writes its own script unless the variant says so, though Windows puts the Latin one first.
			return language == u"sr" && !*script && variant != "latin" ? find_locale(u"sr-Cyrl-" + region).value_or(*found) : *found;
	// English in a region Windows has no English for: the formats of most of the world, not those of the United States.
	if (language == u"en")
		return *locale_of(u"en-GB", 0x809);
	const auto alone = find_locale(language);
	return alone && alone->record ? *find_locale(alone->record->id) : fallback;
}

}

std::optional<Locale> find_locale(uint32_t id)
{
	// The high word names an order of sorting, of which Windows has a few for some languages.
	if (id >> 16 > 5)
		return std::nullopt;
	id &= 0xffff;
	switch (id) {
	case 0: case 0x400: case 0xc00:
		return user_locale();
	case 0x800:
		return system_locale();
	case 0x1400:
		return interface_locale();
	case invariant_id:
		return Locale{invariant_id, u"", record_of(en_us), false};
	}
	std::optional<Locale> found;
	each_name([&](std::u16string_view name, uint32_t known) {
		if (known == id)
			found = locale_of(name, id);
		return !found;
	});
	return found;
}

std::optional<Locale> find_locale(std::u16string_view name)
{
	if (name.empty())
		return find_locale(invariant_id);
	if (name == u"!x-sys-default-locale")
		return system_locale();
	std::optional<Locale> found;
	// The name as Windows writes it, which is the first one its identifier has.
	each_name([&](std::u16string_view known, uint32_t id) {
		if (equal_fold(known, name))
			found = find_locale(id);
		return !found;
	});
	if (!found) {
		// A sort order of its own after an underscore: de-DE_phoneb.
		const auto line = name.find(u'_');
		if (line != name.npos && name.size() - line <= 7)
			return find_locale(name.substr(0, line));
	}
	return found;
}

uint32_t region_of(const Locale &locale) { return locale.record->id; }

namespace {

// Whether the program's manifest asks for UTF-8 as its ANSI code page.
std::atomic<bool> unicode_ansi_page{false};

}

void use_unicode_ansi_page() { unicode_ansi_page = true; }

const Locale &user_locale()
{
	static const Locale chosen = locale_of_host(first_of({"LC_ALL", "LC_TIME", "LANG"}));
	return chosen;
}

const Locale &system_locale()
{
	static const Locale chosen = locale_of_host(first_of({"LC_ALL", "LC_CTYPE", "LANG"}));
	return chosen;
}

const Locale &interface_locale()
{
	static const Locale chosen = locale_of_host(first_of({"LC_ALL", "LC_MESSAGES", "LANG"}));
	return chosen;
}

uint32_t system_ansi_page()
{
	// A language from after the code pages gets UTF-8 for its old programs.
	static const uint32_t page = [] {
		const auto number = locale_number(field(system_locale().record, 0x1004).value_or(u""));
		return number ? number : 65001;
	}();
	return unicode_ansi_page ? 65001 : page;
}

uint32_t system_oem_page()
{
	static const uint32_t page = [] {
		const auto number = locale_number(field(system_locale().record, 0xb).value_or(u""));
		return number > 1 ? number : 65001;
	}();
	return unicode_ansi_page ? 65001 : page;
}

std::vector<Locale> known_locales_list(bool neutral)
{
	std::map<uint32_t, Locale> found;
	each_name([&](std::u16string_view name, uint32_t id) {
		if (is_neutral(id) == neutral && !found.contains(id) && (neutral ? spoken_in(name, id) : record_of(id)))
			found.emplace(id, *locale_of(name, id));
		return true;
	});
	std::vector<Locale> locales;
	for (const auto &[id, locale] : found)
		locales.push_back(locale);
	return locales;
}

uint32_t locale_number(const std::u16string &text)
{
	uint32_t value = 0;
	for (const auto character : text)
		if (character >= u'0' && character <= u'9')
			value = value * 10 + (character - u'0');
		else if (character == u';')
			break;
	return value;
}

namespace {

std::u16string hexadecimal(uint32_t value, int digits)
{
	char text[16];
	std::snprintf(text, sizeof text, "%0*x", digits, value);
	return widen_ascii(text);
}

// The letters of a picture outside its quotes.
std::u16string pattern_letters(std::u16string_view picture)
{
	std::u16string letters;
	bool quoted = false;
	for (const auto character : picture) {
		if (character == u'\'')
			quoted = !quoted;
		letters.push_back(quoted ? u' ' : character);
	}
	return letters;
}

// 0 for the month first, 1 for the day and 2 for the year.
std::u16string date_order(std::u16string_view picture)
{
	const auto letters = pattern_letters(picture);
	std::u16string plain;
	// The name of the day is not one of the numbers.
	for (size_t at = 0; at < letters.size();) {
		const size_t end = std::min(letters.find_first_not_of(letters[at], at), letters.size());
		if (letters[at] != u'd' || end - at < 3)
			plain.append(letters, at, end - at);
		at = end;
	}
	const auto first = plain.find_first_of(u"dMy");
	return first == plain.npos || plain[first] == u'M' ? u"0" : plain[first] == u'd' ? u"1" : u"2";
}

// FONTSIGNATURE as text: the ranges of Unicode the language is written in and the code pages that hold it.
std::u16string font_signature(const LocaleRecord *record)
{
	struct Script { std::u16string_view name; std::array<uint32_t, 4> ranges; };
	static constexpr Script scripts[] = {{u"Latn", {0x0000002f, 0, 0, 0}}, {u"Cyrl", {0x00000203, 0, 0, 0}}, {u"Grek", {0x00000083, 0, 0, 0}},
		{u"Hebr", {0x00000801, 0, 0, 0}}, {u"Arab", {0x00002001, 0, 0, 0}}, {u"Thai", {0x01000001, 0, 0, 0}}, {u"Deva", {0x00008000, 0, 0, 0}},
		{u"Hani", {0x00000001, 0x28cf0000, 0, 0}}, {u"Hang", {0x00000001, 0x29d70000, 0, 0}}, {u"Armn", {0x00000400, 0, 0, 0}}, {u"Geor", {0x04000000, 0, 0, 0}}};
	static constexpr std::pair<uint32_t, uint32_t> page_bits[] = {{1252, 0}, {1250, 1}, {1251, 2}, {1253, 3}, {1254, 4}, {1255, 5}, {1256, 6}, {1257, 7}, {1258, 8},
		{874, 16}, {932, 17}, {936, 18}, {949, 19}, {950, 20}};
	std::array<uint32_t, 8> words{0x0000002f, 0, 0, 0x80000000U, 0, 0, 0, 0};
	const auto written = field(record, 0x6c).value_or(u"Latn;");
	for (const auto &script : scripts)
		if (written.starts_with(script.name))
			for (size_t index = 0; index < 4; ++index)
				words[index] |= script.ranges[index];
	const auto page = locale_number(field(record, 0x1004).value_or(u""));
	for (const auto &[number, bit] : page_bits)
		if (number == page)
			words[4] = words[6] = 1U << bit;
	std::u16string text(16, u'\0');
	std::memcpy(text.data(), words.data(), sizeof words);
	return text;
}

// The invariant locale where it differs from US English.
std::optional<std::u16string> invariant_text(uint32_t type)
{
	switch (type) {
	case 0x5c: case 0x6d: return u"";
	case 0x4: case 0x1001: case 0x6f: return u"Invariant Language";
	case 0x8: case 0x1002: case 0x6: return u"Invariant Country";
	case 0x2: case 0x72: return u"Unknown Locale (127)";
	case 0x73: return u"Invariant Language (Invariant Country)";
	case 0x3: case 0x7: return u"IVL";
	case 0x59: return u"iv";
	case 0x5a: return u"IV";
	case 0x67: case 0x68: return u"ivl";
	case 0xd: return u"0";
	case 0x14: return u"\u00a4";
	case 0x15: return u"XDR";
	case 0x1007: case 0x1008: return u"International Monetary Fund";
	case 0x1f: return u"MM/dd/yyyy";
	case 0x20: return u"dddd, dd MMMM yyyy";
	case 0x1003: return u"HH:mm:ss";
	case 0x79: return u"HH:mm";
	case 0x1006: return u"yyyy MMMM";
	case 0x78: return u"MMMM dd";
	case 0x100a: return u"9";
	case 0x5b: return u"244";
	default: return std::nullopt;
	}
}
