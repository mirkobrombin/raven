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
		// An underscore stands for a hyphen, or before a sort order of its own: en_US, de-DE_phoneb.
		const auto line = name.find(u'_');
		if (line != name.npos) {
			std::u16string hyphened(name);
			hyphened[line] = u'-';
			if (auto known = find_locale(hyphened))
				return known;
		}
		if (line != name.npos && name.size() - line <= 7)
			return find_locale(name.substr(0, line));
	}
	return found;
}

namespace {

struct SortedLocale {
	uint32_t id;
	std::u16string_view name;
};

constexpr SortedLocale sorted_locales[]{
	{0x10407, u"de-DE_phoneb"}, {0x1040e, u"hu-HU_technl"}, {0x10437, u"ka-GE_modern"}, {0x20804, u"zh-CN_stroke"}, {0x21004, u"zh-SG_stroke"},
	{0x21404, u"zh-MO_stroke"}, {0x30404, u"zh-TW_pronun"}, {0x40404, u"zh-TW_radstr"}, {0x40411, u"ja-JP_radstr"}, {0x40c04, u"zh-HK_radstr"},
	{0x41404, u"zh-MO_radstr"}
};

}

std::u16string_view sorted_locale_name(uint32_t id)
{
	for (const auto &known : sorted_locales)
		if (known.id == id)
			return known.name;
	return {};
}

uint32_t sorted_locale_id(std::u16string_view name)
{
	for (const auto &known : sorted_locales)
		if (equal_fold(known.name, name))
			return known.id;
	return 0;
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

// Everything GetLocaleInfo knows, from the fields a locale is given by.
template <typename Fields>
std::optional<std::u16string> text_from(const Locale &locale, uint32_t type, const Fields &given)
{
	const auto of = [&given](uint32_t kind) { return given(kind).value_or(u""); };
	const auto truth = [](bool value) { return std::u16string(value ? u"1" : u"0"); };
	const auto has = [](const std::u16string &text, std::u16string_view part) { return pattern_letters(text).find(part) != std::u16string::npos; };
	// The orders of money say where the sign and the symbol go and what is between them.
	const auto negative = [&] { return std::min<uint32_t>(locale_number(of(0x1c)), 15); };
	const auto positive = [&] { return std::min<uint32_t>(locale_number(of(0x1b)), 3); };
	switch (type) {
	case 0x1: case 0x9: return hexadecimal(locale.id, 4);
	case 0x2: return of(0x72);
	case 0x6: return of(0x1002);
	case 0x6f: return of(0x1001);
	case 0xa: return of(0x5);
	case 0x11: return u"2";
	case 0x12: case 0x24: case 0x1010: return u"1";
	case 0x1a: return of(0x19);
	case 0x21: return date_order(of(0x1f));
	case 0x22: return date_order(of(0x20));
	case 0x23: return truth(has(of(0x1003), u"H"));
	case 0x25: return truth(has(of(0x1003), u"HH") || has(of(0x1003), u"hh"));
	case 0x26: return truth(has(of(0x1f), u"dd"));
	case 0x27: return truth(has(of(0x1f), u"MM"));
	case 0x50: return u"";
	case 0x51: return u"-";
	case 0x52: return positive() & 1 ? u"1" : u"3";
	case 0x53: return std::u16string(1, u"0342013413424300"[negative()]);
	case 0x54: return truth(positive() == 0 || positive() == 2);
	case 0x55: return truth(positive() >= 2);
	case 0x56: return truth(negative() < 4 || negative() == 9 || negative() == 11 || negative() == 12 || negative() == 14);
	case 0x57: return truth(negative() > 7);
	case 0x58: return font_signature(locale.record);
	case 0x5d: return has(of(0x1003), u"HH") || has(of(0x1003), u"hh") ? u"hh:mm:ss" : u"h:mm:ss";
	case 0x5e: return hexadecimal(locale.record->id, 4) + u":0000" + hexadecimal(locale.record->id, 4);
	case 0x71: return truth(locale.neutral);
	case 0x7b: return locale.neutral ? of(0x5c) : locale.name;
	case 0x7c: return of(0x78);
	case 0x7e: return of(0x28).substr(0, 1);
	case 0x7f: return of(0x29).substr(0, 1);
	case 0x1005: return truth(pattern_letters(of(0x1003)).starts_with(u"t"));
	case 0x100b: return u"0";
	case 0x100e: case 0x100f: return u"";
	case 0x1013: return u"Default";
	}
	return given(type);
}

}

std::optional<std::u16string> locale_text(const Locale &locale, uint32_t type, bool genitive)
{
	const auto given = [&](uint32_t kind) -> std::optional<std::u16string> {
		if (locale.id == invariant_id)
			if (const auto own = invariant_text(kind))
				return own;
		return field(locale.record, kind);
	};
	if (genitive && ((type >= 0x38 && type <= 0x43) || (type >= 0x44 && type <= 0x4f)))
		if (const auto inside = field(locale.record, type < 0x44 ? genitive_months + type - 0x38 : genitive_short_months + type - 0x44); inside && !inside->empty())
			return inside;
	if (type >= genitive_months)
		return std::nullopt;
	if (locale.neutral) {
		// A language alone has no region to say anything of.
		if (type == 0x5c)
			return locale.name;
		if (type == 0x6d) {
			const auto line = locale.name.rfind(u'-');
			return line == locale.name.npos ? u"" : locale.name.substr(0, line);
		}
		// Traditional Chinese is that of Hong Kong, but abbreviated as Taiwan's; Chinese alone names no script.
		if (type == 0x3 && locale.name == u"zh-Hant")
			return u"CHT";
		if (type == 0x1001 && locale.name == u"zh")
			return u"Chinese";
		if (type == 0x2 || type == 0x72)
			return given(0x1001);
		if (type == 0x73)
			return given(0x4);
	}
	if (locale.id == invariant_id)
		if (const auto own = invariant_text(type))
			return own;
	return text_from(locale, type, given);
}

std::u16string locale_era(const Locale &locale) { return field(locale.record, era).value_or(u""); }

std::u16string locale_calendar_name(const Locale &locale) { return field(locale.record, calendar_name).value_or(u""); }

// ---- what the user changed ----

namespace {

struct SettingName {
	uint32_t type;
	const char16_t *name;
};
constexpr SettingName setting_names[] = {{0x1009, u"iCalendarType"}, {0x5, u"iCountry"}, {0x19, u"iCurrDigits"}, {0x1b, u"iCurrency"}, {0x21, u"iDate"},
	{0x11, u"iDigits"}, {0x100c, u"iFirstDayOfWeek"}, {0x100d, u"iFirstWeekOfYear"}, {0x12, u"iLZero"}, {0xd, u"iMeasure"}, {0x1c, u"iNegCurr"},
	{0x1010, u"iNegNumber"}, {0x100a, u"iPaperSize"}, {0x23, u"iTime"}, {0x1005, u"iTimePrefix"}, {0x25, u"iTLZero"}, {0x1014, u"NumShape"}, {0x28, u"s1159"},
	{0x29, u"s2359"}, {0x6, u"sCountry"}, {0x14, u"sCurrency"}, {0x1d, u"sDate"}, {0xe, u"sDecimal"}, {0x10, u"sGrouping"}, {0x3, u"sLanguage"}, {0xc, u"sList"},
	{0x20, u"sLongDate"}, {0x16, u"sMonDecimalSep"}, {0x18, u"sMonGrouping"}, {0x17, u"sMonThousandSep"}, {0x13, u"sNativeDigits"}, {0x51, u"sNegativeSign"},
	{0x50, u"sPositiveSign"}, {0x1f, u"sShortDate"}, {0x79, u"sShortTime"}, {0xf, u"sThousand"}, {0x1e, u"sTime"}, {0x1003, u"sTimeFormat"}, {0x1006, u"sYearMonth"}};
// What a program may not change: where the user is and what follows from the pictures.
constexpr uint32_t fixed_types[] = {0x3, 0x5, 0x6, 0x21, 0x23, 0x25, 0x1005};
constexpr std::u16string_view settings_place = u"Control Panel\\International";
constexpr uint64_t current_user = 0x80000001, local_machine = 0x80000002;

const char16_t *setting_name(uint32_t type)
{
	const auto found = std::find_if(std::begin(setting_names), std::end(setting_names), [type](const auto &setting) { return setting.type == type; });
	return found == std::end(setting_names) ? nullptr : found->name;
}

std::optional<std::u16string> read_text(NativeRegistry &hive, uint64_t key, std::u16string_view name)
{
	uint32_t type = 0;
	std::vector<uint8_t> data;
	if (hive.query(key, name, type, data) || type != 1)
		return std::nullopt;
	std::u16string text(data.size() / 2, u'\0');
	std::memcpy(text.data(), data.data(), text.size() * 2);
	return text.substr(0, text.find(u'\0'));
}

uint32_t write_text(NativeRegistry &hive, uint64_t key, std::u16string_view name, const std::u16string &text)
{
	return hive.set(key, name, 1, {reinterpret_cast<const uint8_t *>(text.c_str()), (text.size() + 1) * 2});
}

struct OpenKey {
	OpenKey(NativeRegistry &hive, uint64_t root, std::u16string_view path) : hive(hive)
	{
		uint32_t disposition = 0;
		if (hive.create(root, path, key, disposition))
			key = 0;
	}
	~OpenKey()
	{
		if (key)
			hive.close(key);
	}
	OpenKey(const OpenKey &) = delete;
	OpenKey &operator=(const OpenKey &) = delete;
	NativeRegistry &hive;
	uint64_t key = 0;
};

// A picture with the marks between its numbers replaced by others.
std::u16string with_separator(const std::u16string &picture, std::u16string_view old, std::u16string_view separator)
{
	std::u16string text = picture;
	if (old.empty())
		return text;
	for (size_t at = 0; (at = text.find(old, at)) != text.npos; at += separator.size())
		text.replace(at, old.size(), separator);
	return text;
}

}

// The registry follows the host's locale: what is there for another one is written anew, as Windows does when the user picks a region.
static void write_locale_settings(NativeRegistry &hive)
{
	const auto &user = user_locale();
	const OpenKey own(hive, current_user, settings_place);
	const auto number = hexadecimal(user.id, 8);
	if (!own.key)
		return;
	if (read_text(hive, own.key, u"Locale") != number) {
		for (const auto &setting : setting_names)
			write_text(hive, own.key, setting.name, locale_text(user, setting.type).value_or(u""));
		write_text(hive, own.key, u"Locale", number);
		write_text(hive, own.key, u"LocaleName", user.name);
		const OpenKey place(hive, current_user, std::u16string(settings_place) + u"\\Geo");
		if (place.key) {
			write_text(hive, place.key, u"Nation", locale_text(user, 0x5b).value_or(u"244"));
			write_text(hive, place.key, u"Name", locale_text(user, 0x5a).value_or(u"US"));
		}
	}
	const OpenKey languages(hive, local_machine, u"System\\CurrentControlSet\\Control\\Nls\\Language");
	const auto system = hexadecimal(system_locale().id, 4);
	if (languages.key && read_text(hive, languages.key, u"Default") != system) {
		write_text(hive, languages.key, u"Default", system);
		write_text(hive, languages.key, u"InstallLanguage", hexadecimal(interface_locale().id, 4));
	}
	const OpenKey pages(hive, local_machine, u"System\\CurrentControlSet\\Control\\Nls\\CodePage");
	const auto ansi = widen_ascii(std::to_string(system_ansi_page())), oem = widen_ascii(std::to_string(system_oem_page()));
	if (pages.key && (read_text(hive, pages.key, u"ACP") != ansi || read_text(hive, pages.key, u"OEMCP") != oem)) {
		write_text(hive, pages.key, u"ACP", ansi);
		write_text(hive, pages.key, u"OEMCP", oem);
		write_text(hive, pages.key, u"MACCP", locale_text(system_locale(), 0x1011).value_or(u"10000"));
	}
}

LocaleSettings::LocaleSettings(NativeRegistry &hive) : hive(hive) { write_locale_settings(hive); }

void LocaleSettings::load()
{
	if (loaded)
		return;
	loaded = true;
	uint64_t key = 0;
	if (hive.open(current_user, settings_place, key))
		return;
	if (read_text(hive, key, u"Locale") == hexadecimal(user_locale().id, 8))
		for (const auto &setting : setting_names) {
			const auto value = read_text(hive, key, setting.name);
			if (value && *value != locale_text(user_locale(), setting.type) && std::find(std::begin(fixed_types), std::end(fixed_types), setting.type) == std::end(fixed_types))
				changes[setting.type] = *value;
		}
	hive.close(key);
}

std::optional<std::u16string> LocaleSettings::changed(uint32_t type)
{
	const std::lock_guard lock(guard);
	load();
	const auto found = changes.find(type);
	return found == changes.end() ? std::nullopt : std::optional(found->second);
}

std::optional<std::u16string> LocaleSettings::text(const Locale &locale, uint32_t type)
{
	if (locale.id != user_locale().id)
		return locale_text(locale, type);
	const std::lock_guard lock(guard);
	load();
	if (changes.empty())
		return locale_text(locale, type);
	if (const auto found = changes.find(type); found != changes.end())
		return found->second;
	return text_from(locale, type, [&](uint32_t kind) -> std::optional<std::u16string> {
		const auto found = changes.find(kind);
		return found != changes.end() ? found->second : field(locale.record, kind);
	});
}

bool LocaleSettings::change(uint32_t type, const std::u16string &text)
{
	const char16_t *name = setting_name(type);
	if (!name || std::find(std::begin(fixed_types), std::end(fixed_types), type) != std::end(fixed_types))
		return false;
	std::map<uint32_t, std::u16string> written{{type, text}};
	const auto now = [&](uint32_t kind) { return this->text(user_locale(), kind).value_or(u""); };
	// The marks between numbers are part of the pictures, and a new picture may bring its own.
	if (type == 0x1d) {
		written[0x1f] = with_separator(now(0x1f), now(0x1d), text);
	} else if (type == 0x1e) {
		written[0x1003] = with_separator(now(0x1003), now(0x1e), text);
		written[0x79] = with_separator(now(0x79), now(0x1e), text);
	} else if (type == 0x1f || type == 0x1003) {
		const auto letters = pattern_letters(text);
		const auto first = letters.find_first_of(u"dMyHhm"), mark = first == letters.npos ? first : letters.find_first_not_of(letters[first], first);
		const auto next = mark == letters.npos ? mark : letters.find_first_of(u"dMyHhms", mark);
		if (next != letters.npos)
			written[type == 0x1f ? 0x1d : 0x1e] = text.substr(mark, next - mark);
	}
	const std::lock_guard lock(guard);
	load();
	const OpenKey key(hive, current_user, settings_place);
	for (const auto &[kind, value] : written) {
		changes[kind] = value;
		if (key.key)
			write_text(hive, key.key, setting_name(kind), value);
	}
	return true;
}

uint32_t LocaleSettings::region()
{
	uint64_t key = 0;
	std::optional<std::u16string> nation;
	if (!hive.open(current_user, std::u16string(settings_place) + u"\\Geo", key)) {
		nation = read_text(hive, key, u"Nation");
		hive.close(key);
	}
	const uint32_t number = locale_number(nation.value_or(u""));
	return number ? number : locale_number(locale_text(user_locale(), 0x5b).value_or(u"244"));
}

void LocaleSettings::set_region(uint32_t number)
{
	const OpenKey key(hive, current_user, std::u16string(settings_place) + u"\\Geo");
	if (key.key)
		write_text(hive, key.key, u"Nation", widen_ascii(std::to_string(number)));
}

uint32_t LocaleSettings::last_short_year()
{
	uint64_t key = 0;
	uint32_t year = 0;
	if (!hive.open(current_user, std::u16string(settings_place) + u"\\Calendars\\TwoDigitYearMax", key)) {
		year = locale_number(read_text(hive, key, u"1").value_or(u""));
		hive.close(key);
	}
	return year ? year : 2049;
}

void LocaleSettings::set_last_short_year(uint32_t year)
{
	const OpenKey key(hive, current_user, std::u16string(settings_place) + u"\\Calendars\\TwoDigitYearMax");
	if (key.key)
		write_text(hive, key.key, u"1", widen_ascii(std::to_string(year)));
}

// ---- the languages of the interface ----

void InterfaceLanguages::set_thread(uint32_t thread, std::vector<Locale> languages)
{
	const std::lock_guard lock(guard);
	if (languages.empty())
		threads.erase(thread);
	else
		threads[thread] = std::move(languages);
}

void InterfaceLanguages::set_process(std::vector<Locale> languages)
{
	const std::lock_guard lock(guard);
	process = std::move(languages);
}

std::vector<Locale> InterfaceLanguages::of_thread(uint32_t thread)
{
	const std::lock_guard lock(guard);
	const auto found = threads.find(thread);
	return found == threads.end() ? std::vector<Locale>() : found->second;
}

std::vector<Locale> InterfaceLanguages::of_process()
{
	const std::lock_guard lock(guard);
	return process;
}

std::optional<Locale> InterfaceLanguages::chosen(uint32_t thread)
{
	const std::lock_guard lock(guard);
	const auto found = threads.find(thread);
	if (found != threads.end())
		return found->second.front();
	return process.empty() ? std::nullopt : std::optional(process.front());
}

InterfaceLanguages &interface_languages()
{
	static InterfaceLanguages languages;
	return languages;
}

std::vector<uint32_t> interface_order(uint32_t thread, uint32_t thread_locale)
{
	std::vector<uint32_t> order;
	for (const auto &list : {interface_languages().of_thread(thread), interface_languages().of_process()})
		for (const auto &language : list)
			order.push_back(language.id);
	if ((thread_locale & 0xffff) != user_locale().id)
		order.push_back(thread_locale & 0xffff);
	order.push_back(interface_locale().id);
	return order;
}

size_t language_rank(uint32_t language, std::span<const uint32_t> order)
{
	constexpr uint32_t chinese = 0x04, english = 0x09;
	const uint32_t primary = language & 0x3ff;
	// Taiwan, Hong Kong and Macao read traditional Chinese; the other regions cannot serve them, nor they those.
	const auto traditional = [](uint32_t id) { return id == 0x404 || id == 0xc04 || id == 0x1404 || id == 0x7c04; };
	for (size_t index = 0; index < order.size(); ++index) {
		if (language == order[index])
			return index * 3;
		if (primary != (order[index] & 0x3ff) || !primary || (primary == chinese && traditional(language) != traditional(order[index])))
			continue;
		return index * 3 + (language == primary ? 1 : 2);
	}
	const size_t after = order.size() * 3;
	return !language ? after : language == 0x409 ? after + 1 : language == english ? after + 2 : primary == english ? after + 3 : after + 4;
}

}
