#include "kernel_context.h"
#include "locale_arguments.h"
#include "locale_format.h"
#include "text.h"

#include <algorithm>
#include <cstring>
#include <ctime>

// The locales as programs ask for them: their names and numbers, what each says of its language and region, dates and times written its
// way, the languages of the interface and the regions of the world.

namespace raven {

namespace {

constexpr uint32_t return_number = 0x20000000, return_genitive = 0x10000000, allow_neutral = 0x08000000;
constexpr uint32_t error_invalid_flags = 1004, error_insufficient_buffer = 122, error_invalid_parameter = 87;

// Writes a text with its terminator and answers its length with it; without a capacity only the length.
void answer_text(ApiCall &call, std::u16string_view text, uint64_t buffer, int32_t capacity)
{
	const size_t needed = text.size() + 1;
	if (capacity < 0 || (capacity && !buffer)) {
		call.fail(error_invalid_parameter);
		return;
	}
	if (capacity && size_t(capacity) < needed) {
		call.fail(error_insufficient_buffer);
		return;
	}
	if (capacity)
		call.put_wide(buffer, std::u16string(text), size_t(capacity));
	call.ret(needed);
}

// The locale with a region a language alone stands for.
Locale with_region(const Locale &locale)
{
	return locale.neutral ? find_locale(region_of(locale)).value_or(locale) : locale;
}

// The kinds that are numbers, which LOCALE_RETURN_NUMBER gives as such.
bool is_number(uint32_t kind)
{
	static constexpr uint32_t kinds[] = {0x1, 0x5, 0x9, 0xa, 0xb, 0xd, 0x11, 0x12, 0x19, 0x1a, 0x1b, 0x1c, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x52, 0x53, 0x54,
		0x55, 0x56, 0x57, 0x5b, 0x70, 0x71, 0x74, 0x75, 0x1004, 0x1005, 0x1009, 0x100a, 0x100b, 0x100c, 0x100d, 0x1010, 0x1011, 0x1012, 0x1014};
	return std::find(std::begin(kinds), std::end(kinds), kind) != std::end(kinds);
}

uint32_t number_of(const std::u16string &text, uint32_t kind)
{
	if (kind != 0x1 && kind != 0x9)
		return locale_number(text);
	uint32_t value = 0;
	for (const auto digit : text)
		value = value * 16 + (digit <= u'9' ? digit - u'0' : digit - u'a' + 10);
	return value;
}

constexpr uint32_t font_signature = 0x58;

void locale_info(KernelContext &context, ApiCall &call, const std::optional<Locale> &locale, bool wide)
{
	const uint32_t flags = call.u32(1), kind = flags & 0xffff;
	const uint64_t buffer = call[2];
	const int32_t capacity = call.i32(3);
	const auto known = locale ? locale_text(*locale, kind, flags & return_genitive) : std::nullopt;
	if (!known || capacity < 0 || (capacity && !buffer)) {
		call.fail(error_invalid_parameter);
		return;
	}
	const auto text = flags & return_genitive ? *known : locale_answer(context, *locale, kind, flags);
	if (flags & return_number) {
		if (!is_number(kind)) {
			call.fail(error_invalid_flags);
			return;
		}
		// The capacity counts characters: two wide ones hold the number.
		const int32_t needed = wide ? 2 : 4;
		if (capacity && capacity < needed) {
			call.fail(error_insufficient_buffer);
			return;
		}
		if (capacity)
			call.store<uint32_t>(buffer, number_of(text, kind));
		call.ret(uint32_t(needed));
		return;
	}
	if (kind == font_signature) {
		// A structure rather than a text: it has no terminator.
		const size_t units = wide ? text.size() : text.size() * 2;
		if (capacity && size_t(capacity) < units) {
			call.fail(error_insufficient_buffer);
			return;
		}
		if (capacity)
			call.write(buffer, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(text.data()), text.size() * 2));
		call.ret(units);
		return;
	}
	if (wide) {
		answer_text(call, text, buffer, capacity);
		return;
	}
	const auto narrow = to_ansi(text, narrow_page(*locale, flags));
	if (capacity && size_t(capacity) <= narrow.size()) {
		call.fail(error_insufficient_buffer);
		return;
	}
	if (capacity)
		call.put_narrow(buffer, narrow, size_t(capacity));
	call.ret(narrow.size() + 1);
}

void register_names(ApiRegistry &registry, KernelContext &context)
{
	registry.add("GetUserDefaultLCID", 0, [](ApiCall &call) { call.ret(user_locale().id); });
	registry.add("GetSystemDefaultLCID", 0, [](ApiCall &call) { call.ret(system_locale().id); });
	registry.add("GetUserDefaultLangID", 0, [](ApiCall &call) { call.ret(user_locale().id); });
	registry.add("GetSystemDefaultLangID", 0, [](ApiCall &call) { call.ret(system_locale().id); });
	registry.add("GetThreadLocale", 0, [&context](ApiCall &call) { call.ret(context.environment.thread_locale()); });
	registry.add("SetThreadLocale", 1, [&context](ApiCall &call) {
		const auto locale = find_locale(call.u32(0));
		if (!locale) {
			call.fail(error_invalid_parameter);
			return;
		}
		context.environment.set_thread_locale(with_region(*locale).id | (call.u32(0) & 0xf0000));
		call.ret(1);
	});
	// The numbers that stand for a default give that locale, a language alone its region, and any other number itself.
	registry.add("ConvertDefaultLocale", 1, [](ApiCall &call) {
		const uint32_t number = call.u32(0);
		const auto locale = find_locale(number);
		call.ret(locale ? with_region(*locale).id | (number & 0xf0000) : number);
	});
	registry.add("IsValidLocale", 2, [](ApiCall &call) {
		const uint32_t number = call.u32(0);
		call.ret(number && number != 0x400 && number != 0x800 && find_locale(number));
	});
	registry.add("IsValidLocaleName", 1, [](ApiCall &call) {
		const auto name = call[0] ? call.wide(call[0], 86) : std::u16string(u"!");
		call.ret(!name.starts_with(u'!') && find_locale(name));
	});
	// The closest locale to a name: itself, or what is left of it without its last parts; an empty text when nothing is close.
	registry.add("ResolveLocaleName", 3, [](ApiCall &call) {
		auto name = call[0] ? call.wide(call[0], 86) : user_locale().name;
		std::optional<Locale> found;
		while (!(found = find_locale(name))) {
			const auto part = name.find_last_of(u"-_");
			if (part == name.npos)
				break;
			name.resize(part);
		}
		answer_text(call, found ? with_region(*found).name : u"", call[1], call[1] ? call.i32(2) : 0);
	});
	registry.add("GetUserDefaultLocaleName", 2, [](ApiCall &call) { answer_text(call, user_locale().name, call[0], call.i32(1)); });
	registry.add("GetSystemDefaultLocaleName", 2, [](ApiCall &call) { answer_text(call, system_locale().name, call[0], call.i32(1)); });
	// A name the tables do not have, as the culture-neutral "x-none" programs use, is not a locale. No name is the user's, the empty one
	// the invariant locale; a language alone stands for its region unless the flags say it may be itself.
	registry.add("LocaleNameToLCID", 2, [](ApiCall &call) {
		if (const uint32_t sorted = call[0] ? sorted_locale_id(call.wide(call[0], 86)) : 0) {
			call.ret(sorted);
			return;
		}
		const auto locale = locale_argument(call, 0, true);
		if (!locale) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.ret(call.u32(1) & allow_neutral ? locale->id : with_region(*locale).id);
	});
	registry.add("LCIDToLocaleName", 4, [](ApiCall &call) {
		if (const auto sorted = sorted_locale_name(call.u32(0)); !sorted.empty()) {
			answer_text(call, sorted, call[1], call.i32(2));
			return;
		}
		const auto locale = find_locale(call.u32(0));
		if (!locale) {
			call.fail(error_invalid_parameter);
			return;
		}
		answer_text(call, call.u32(3) & allow_neutral ? locale->name : with_region(*locale).name, call[1], call.i32(2));
	});
	registry.add("GetLocaleInfoW", 4, [&context](ApiCall &call) { locale_info(context, call, locale_argument(call, 0, false), true); });
	registry.add("GetLocaleInfoA", 4, [&context](ApiCall &call) { locale_info(context, call, locale_argument(call, 0, false), false); });
	registry.add("GetLocaleInfoEx", 4, [&context](ApiCall &call) { locale_info(context, call, locale_argument(call, 0, true), true); });
	// The user's own settings, which are kept for the locale of the user alone.
	registry.add("SetLocaleInfoW", 3, [&context](ApiCall &call) {
		const uint32_t kind = call.u32(1) & 0xffff;
		if (!call[2] || !find_locale(call.u32(0))) {
			call.fail(error_invalid_parameter);
			return;
		}
		if (!context.locale_settings->change(kind, call.wide(call[2], 80))) {
			call.fail(error_invalid_flags);
			return;
		}
		if (context.locale_changed)
			context.locale_changed();
		call.ret(1);
	});
	// VerLanguageName(language, buffer, characters): the English name of a language, as version resources name the language of their
	// strings. The count leaves out the terminator.
	const auto language_name = [](ApiCall &call, bool wide) {
		const uint32_t number = call.u32(0) & 0xffff;
		const auto locale = number ? find_locale(number) : std::nullopt;
		const auto name = locale ? locale_text(*locale, 0x72).value_or(u"") : std::u16string(u"Language Neutral");
		const size_t capacity = call.u32(2);
		const auto narrow = wide ? std::string() : to_ansi(name, system_ansi_page());
		const size_t length = wide ? name.size() : narrow.size();
		const bool written = call[1] && capacity;
		if (written && wide)
			call.put_wide(call[1], name, capacity);
		else if (written)
			call.put_narrow(call[1], narrow, capacity);
		call.ret(written ? std::min(length, capacity - 1) : length);
	};
	registry.add("VerLanguageNameW", 3, [language_name](ApiCall &call) { language_name(call, true); });
	registry.add("VerLanguageNameA", 3, [language_name](ApiCall &call) { language_name(call, false); });
}

// ---- calendars ----

void register_calendars(ApiRegistry &registry, KernelContext &context)
{
	// GetCalendarInfo: the first value of a kind, or with CAL_RETURN_NUMBER its number in `value`.
	const auto calendar_info = [&context](ApiCall &call, const std::optional<Locale> &locale, uint32_t calendar, uint32_t type, uint64_t buffer, int32_t capacity,
		uint64_t value) {
		const auto values = locale ? calendar_values(context, *locale, calendar, type) : std::vector<std::u16string>();
		const bool number = type & return_number;
		if (values.empty() || (number ? !value || buffer || capacity : value != 0)) {
			call.fail(error_invalid_parameter);
			return;
		}
		if (number) {
			const uint32_t kind = type & 0xffff;
			if (kind != 1 && kind != 3 && kind != 0x30) {
				call.fail(error_invalid_flags);
				return;
			}
			call.store<uint32_t>(value, locale_number(values[0]));
			call.ret(2);
			return;
		}
		answer_text(call, values[0], buffer, capacity);
	};
	registry.add("GetCalendarInfoEx", 7, [calendar_info](ApiCall &call) {
		calendar_info(call, locale_argument(call, 0, true), call.u32(1), call.u32(3), call[4], call.i32(5), call[6]);
	});
	registry.add("GetCalendarInfoW", 6, [calendar_info](ApiCall &call) {
		calendar_info(call, locale_argument(call, 0, false), call.u32(1), call.u32(2), call[3], call.i32(4), call[5]);
	});
	// The one thing of a calendar a user sets: the last year two digits stand for.
	registry.add("SetCalendarInfoW", 4, [&context](ApiCall &call) {
		if (!call[3] || !find_locale(call.u32(0)) || (call.u32(2) & 0xffff) != 0x30) {
			call.fail(call[3] ? error_invalid_flags : error_invalid_parameter);
			return;
		}
		const uint32_t year = call.u32(2) & return_number ? call.load<uint32_t>(call[3]) : locale_number(call.wide(call[3], 8));
		if (year < 99 || year > 9999) {
			call.fail(error_invalid_parameter);
			return;
		}
		context.locale_settings->set_last_short_year(year);
		call.ret(1);
	});
}

// ---- dates and times ----

// A picture taken apart: runs of one letter and what is between them, texts in quotes without the quotes.
struct PicturePart {
	char16_t letter;
	size_t count;
	std::u16string text;
};

std::vector<PicturePart> picture_parts(std::u16string_view format, std::u16string_view letters)
{
	std::vector<PicturePart> parts;
	const auto literal = [&parts](std::u16string_view text) {
		if (parts.empty() || parts.back().letter)
			parts.push_back({0, 0, {}});
		parts.back().text += text;
	};
	for (size_t at = 0; at < format.size();) {
		const char16_t letter = format[at];
		if (letter == u'\'') {
			size_t end = at + 1;
			while (end < format.size()) {
				if (format[end] == u'\'' && end + 1 < format.size() && format[end + 1] == u'\'') {
					literal(u"'");
					end += 2;
				} else if (format[end] == u'\'') {
					break;
				} else {
					literal(format.substr(end++, 1));
				}
			}
			at = end + 1;
			continue;
		}
		const size_t run = std::min(format.find_first_not_of(letter, at), format.size()) - at;
		if (letters.find(letter) != letters.npos)
			parts.push_back({letter, run, {}});
		else
			literal(format.substr(at, run));
		at += run;
	}
	return parts;
}

// Takes the fields of some letters out of a picture with what joined them to the rest: the text before them, or after the last one the
// name of its unit.
void drop_fields(std::vector<PicturePart> &parts, std::u16string_view letters)
{
	const auto dropped = [letters](const PicturePart &part) { return part.letter && letters.find(part.letter) != letters.npos; };
	for (size_t at = 0; at < parts.size();) {
		if (!dropped(parts[at])) {
			++at;
			continue;
		}
		const bool before = at && !parts[at - 1].letter, after = at + 1 < parts.size() && !parts[at + 1].letter;
		const bool last = std::none_of(parts.begin() + ptrdiff_t(at) + 1, parts.end(), [&](const auto &part) { return part.letter && !dropped(part); });
		if (after && (last || !before))
			parts.erase(parts.begin() + ptrdiff_t(at) + 1);
		parts.erase(parts.begin() + ptrdiff_t(at));
		if (before && (!last || !after))
			parts.erase(parts.begin() + ptrdiff_t(--at));
	}
	while (!parts.empty() && !parts.back().letter && !parts.back().text.empty() && parts.back().text.back() == u' ') {
		parts.back().text.pop_back();
		if (parts.back().text.empty())
			parts.pop_back();
	}
}

struct Moment {
	uint16_t year, month, weekday, day, hour, minute, second, millisecond;
};

Moment moment_now()
{
	timespec now{};
	::clock_gettime(CLOCK_REALTIME, &now);
	tm local{};
	::localtime_r(&now.tv_sec, &local);
	return {uint16_t(local.tm_year + 1900), uint16_t(local.tm_mon + 1), uint16_t(local.tm_wday), uint16_t(local.tm_mday), uint16_t(local.tm_hour), uint16_t(local.tm_min),
		uint16_t(local.tm_sec), uint16_t(now.tv_nsec / 1000000)};
}

// Whether the date exists; its day of the week is found out, whatever the program wrote there.
bool settle_date(Moment &moment)
{
	static constexpr uint16_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}, shifts[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
	if (moment.year < 1601 || moment.year > 30827 || !moment.month || moment.month > 12)
		return false;
	const bool leap = moment.year % 4 == 0 && (moment.year % 100 || moment.year % 400 == 0);
	if (!moment.day || moment.day > days[moment.month - 1] + (leap && moment.month == 2))
		return false;
	const uint32_t year = moment.year - (moment.month < 3);
	moment.weekday = uint16_t((year + year / 4 - year / 100 + year / 400 + shifts[moment.month - 1] + moment.day) % 7);
	return true;
}

std::u16string digits(unsigned value, size_t width)
{
	auto text = widen_ascii(std::to_string(value));
	if (text.size() < width)
		text.insert(0, width - text.size(), u'0');
	return text;
}

std::u16string write_date(KernelContext &context, const Locale &locale, uint32_t flags, std::u16string_view format, const Moment &moment)
{
	const auto parts = picture_parts(format, u"dMyg");
	const bool with_day = std::any_of(parts.begin(), parts.end(), [](const auto &part) { return part.letter == u'd' && part.count < 3; });
	const auto of = [&](uint32_t kind) { return locale_answer(context, locale, kind, flags); };
	// The Buddhist calendar, the default one of Thailand, counts its years from another beginning.
	const unsigned year = moment.year + (of(0x1009) == u"7" ? 543 : 0);
	std::u16string text;
	for (const auto &part : parts) {
		const size_t count = part.count;
		switch (part.letter) {
		case 0: text += part.text; break;
		case u'd':
			// The names of the days start with Monday.
			text += count > 3 ? of(0x2a + (moment.weekday + 6) % 7) : count == 3 ? of(0x31 + (moment.weekday + 6) % 7) : digits(moment.day, count);
			break;
		case u'M':
			text += count > 2 ? locale_text(locale, (count > 3 ? 0x38 : 0x44) + moment.month - 1, with_day).value_or(u"") : digits(moment.month, count);
			break;
		case u'y': text += count > 2 ? digits(year, count) : digits(year % 100, count); break;
		default: text += calendar_values(context, locale, 1, 4).at(0);
		}
	}
	return text;
}

std::u16string write_time(KernelContext &context, const Locale &locale, uint32_t flags, std::optional<std::u16string> format, const Moment &moment)
{
	constexpr uint32_t no_minutes = 1, no_seconds = 2, no_marker = 4, whole_day = 8;
	auto parts = picture_parts(format ? *format : locale_answer(context, locale, 0x1003, flags), u"hHmst");
	if (flags & (no_minutes | no_seconds))
		drop_fields(parts, flags & no_minutes ? u"ms" : u"s");
	if (flags & no_marker || (flags & whole_day && !format))
		drop_fields(parts, u"t");
	std::u16string text;
	for (const auto &part : parts)
		switch (part.letter) {
		case 0: text += part.text; break;
		case u'h': case u'H': {
			const bool whole = part.letter == u'H' || flags & whole_day;
			text += digits(whole ? moment.hour : (moment.hour + 11) % 12 + 1, flags & whole_day && !format ? 2 : std::min<size_t>(part.count, 2));
			break;
		}
		case u'm': text += digits(moment.minute, std::min<size_t>(part.count, 2)); break;
		case u's': text += digits(moment.second, std::min<size_t>(part.count, 2)); break;
		default: {
			const auto marker = locale_answer(context, locale, moment.hour < 12 ? 0x28 : 0x29, flags);
			text += part.count > 1 ? marker : marker.substr(0, 1);
		}
		}
	return text;
}

// The pictures of LOCALE_SLONGDATE, LOCALE_SYEARMONTH, LOCALE_SMONTHDAY and LOCALE_SSHORTDATE by the flag that asks for each.
uint32_t date_kind(uint32_t flags) { return flags & 2 ? 0x20 : flags & 8 ? 0x1006 : flags & 0x80 ? 0x78 : 0x1f; }

// Function(locale, flags, moment, picture, buffer, capacity), which name the locale in the Ex form.
void format_moment(KernelContext &context, ApiCall &call, bool date, bool by_name)
{
	const auto locale = locale_argument(call, 0, by_name);
	const uint32_t flags = call.u32(1);
	constexpr uint32_t date_pictures = 0x8b;
	if (!locale || call.i32(5) < 0) {
		call.fail(error_invalid_parameter);
		return;
	}
	if (date && flags & date_pictures && (call[3] || __builtin_popcount(flags & date_pictures) > 1)) {
		call.fail(error_invalid_flags);
		return;
	}
	Moment moment = moment_now();
	if (call[2]) {
		const auto bytes = call.read(call[2], sizeof moment);
		std::memcpy(&moment, bytes.data(), sizeof moment);
	}
	if (date ? !settle_date(moment) : moment.hour > 23 || moment.minute > 59 || moment.second > 59 || moment.millisecond > 999) {
		call.fail(error_invalid_parameter);
		return;
	}
	const auto format = call[3] ? std::optional(call.wide(call[3])) : std::nullopt;
	answer_text(call, date ? write_date(context, *locale, flags, format ? *format : locale_answer(context, *locale, date_kind(flags), flags), moment)
		: write_time(context, *locale, flags, format, moment), call[4], call.i32(5));
}

void register_dates(ApiRegistry &registry, KernelContext &context)
{
	registry.add("GetDateFormatW", 6, [&context](ApiCall &call) { format_moment(context, call, true, false); });
	registry.add("GetDateFormatEx", 7, [&context](ApiCall &call) { format_moment(context, call, true, true); });
	registry.add("GetTimeFormatW", 6, [&context](ApiCall &call) { format_moment(context, call, false, false); });
	registry.add("GetTimeFormatEx", 6, [&context](ApiCall &call) { format_moment(context, call, false, true); });
}

// ---- the languages of the interface ----

constexpr uint32_t language_by_name = 8, merge_system = 0x10, merge_user = 0x20, thread_only = 0x40;

std::u16string language_text(const Locale &locale, bool by_name)
{
	return by_name ? locale.name : locale_text(locale, 0x1).value_or(u"");
}

// A list of languages as names or numbers, each with its terminator and one more at the end; the size counts characters.
void answer_languages(ApiCall &call, const std::vector<Locale> &languages)
{
	if (!call[1] || !call[3]) {
		call.fail(error_invalid_parameter);
		return;
	}
	std::u16string list;
	for (const auto &language : languages)
		list += language_text(language, call.u32(0) & language_by_name) + u'\0';
	if (languages.empty())
		list.push_back(u'\0');
	list.push_back(u'\0');
	const uint32_t capacity = call.load<uint32_t>(call[3]);
	call.store<uint32_t>(call[3], uint32_t(list.size()));
	call.store<uint32_t>(call[1], uint32_t(languages.size()));
	if (call[2]) {
		if (capacity < list.size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		call.write(call[2], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(list.data()), list.size() * 2));
	}
	call.ret(1);
}

// The languages of such a list a program gives, those Windows does not have left out.
std::vector<Locale> languages_at(ApiCall &call, uint64_t address, bool by_name)
{
	std::vector<Locale> languages;
	while (address && languages.size() < 5) {
		const auto text = call.wide(address, 86);
		if (text.empty())
			break;
		address += (text.size() + 1) * 2;
		uint32_t number = 0;
		for (const auto digit : by_name ? std::u16string() : text)
			number = number * 16 + (digit <= u'9' ? digit - u'0' : (digit | 0x20) - u'a' + 10);
		if (const auto language = by_name ? find_locale(text) : find_locale(number); language && language->id != 0x7f)
			languages.push_back(*language);
	}
	return languages;
}

void add_language(std::vector<Locale> &languages, const Locale &language)
{
	if (std::none_of(languages.begin(), languages.end(), [&](const auto &known) { return known.id == language.id; }))
		languages.push_back(language);
}

void register_interface_languages(ApiRegistry &registry, KernelContext &context)
{
	registry.add("GetUserDefaultUILanguage", 0, [](ApiCall &call) { call.ret(interface_locale().id); });
	registry.add("GetSystemDefaultUILanguage", 0, [](ApiCall &call) { call.ret(interface_locale().id); });
	registry.add("GetThreadUILanguage", 0, [&context](ApiCall &call) {
		call.ret(interface_languages().chosen(context.environment.thread_id()).value_or(interface_locale()).id);
	});
	registry.add("SetThreadUILanguage", 1, [&context](ApiCall &call) {
		const uint32_t number = call.u32(0) & 0xffff;
		const uint32_t thread = context.environment.thread_id();
		const auto language = number ? find_locale(number) : std::nullopt;
		if (!number || language)
			interface_languages().set_thread(thread, language ? std::vector{*language} : std::vector<Locale>());
		call.ret(number ? number : interface_languages().chosen(thread).value_or(interface_locale()).id);
	});
	registry.add("GetThreadPreferredUILanguages", 4, [&context](ApiCall &call) {
		const uint32_t flags = call.u32(0);
		auto languages = interface_languages().of_thread(context.environment.thread_id());
		if (!(flags & thread_only)) {
			for (const auto &language : interface_languages().of_process())
				add_language(languages, language);
			if (languages.empty() || flags & merge_user)
				add_language(languages, interface_locale());
			// Each language falls back to the one without its region, and all of them to the system's.
			if (flags & (merge_user | merge_system)) {
				for (const auto &language : std::vector(languages))
					if (const auto parent = find_locale(locale_text(language, 0x6d).value_or(u"")); parent && parent->id != 0x7f)
						add_language(languages, *parent);
			}
		}
		answer_languages(call, languages);
	});
	registry.add("GetUserPreferredUILanguages", 4, [](ApiCall &call) { answer_languages(call, {interface_locale()}); });
	registry.add("GetSystemPreferredUILanguages", 4, [](ApiCall &call) { answer_languages(call, {interface_locale()}); });
	registry.add("GetProcessPreferredUILanguages", 4, [](ApiCall &call) {
		const auto languages = interface_languages().of_process();
		answer_languages(call, languages.empty() ? std::vector{interface_locale()} : languages);
	});
	registry.add("SetThreadPreferredUILanguages", 3, [&context](ApiCall &call) {
		const auto languages = languages_at(call, call[1], call.u32(0) & language_by_name);
		// A call for the filters alone changes no language.
		if (call[1] || !(call.u32(0) & 0x301))
			interface_languages().set_thread(context.environment.thread_id(), languages);
		if (call[2])
			call.store<uint32_t>(call[2], uint32_t(languages.size()));
		call.ret(1);
	});
	registry.add("SetProcessPreferredUILanguages", 3, [](ApiCall &call) {
		const auto languages = languages_at(call, call[1], call.u32(0) & language_by_name);
		interface_languages().set_process(languages);
		if (call[2])
			call.store<uint32_t>(call[2], uint32_t(languages.size()));
		call.ret(1);
	});
}

// ---- the regions ----

struct GeoRegion {
	std::u16string_view two, three, number, name, currency, symbol;
	uint32_t id;
};
#define GEO_REGION(two, three, number, name, currency, symbol, id) GeoRegion{u##two, u##three, u##number, u##name, u##currency, u##symbol, id},
constexpr GeoRegion geo_regions[] = {
#include "geo_regions.inc"
};
#undef GEO_REGION

template <typename Test>
const GeoRegion *region_where(Test test)
{
	const auto found = std::find_if(std::begin(geo_regions), std::end(geo_regions), test);
	return found == std::end(geo_regions) ? nullptr : found;
}

// A region by its two-letter code, in either case, or by its three-digit number, as GetGeoInfoEx names one.
const GeoRegion *region_named(std::u16string_view place)
{
	return region_where([place](const auto &region) { return place == region.number || equal_fold(place, region.two); });
}

const GeoRegion *region_numbered(uint32_t id)
{
	return region_where([id](const auto &region) { return region.id == id; });
}

std::optional<std::u16string> region_text(const GeoRegion &region, uint32_t kind)
{
	// GEO_NATION, GEO_ISO2, GEO_ISO3, GEO_FRIENDLYNAME, GEO_OFFICIALNAME, GEO_ISO_UN_NUMBER, GEO_CURRENCYCODE, GEO_CURRENCYSYMBOL,
	// GEO_NAME and GEO_ID.
	switch (kind) {
	case 1: case 18: return widen_ascii(std::to_string(region.id));
	case 4: case 17: return std::u16string(region.two);
	case 5: return std::u16string(region.three);
	case 8: case 9: return std::u16string(region.name);
	case 12: return std::u16string(region.number);
	case 15: return std::u16string(region.currency);
	case 16: return std::u16string(region.symbol);
	default: return std::nullopt;
	}
}

void register_regions(ApiRegistry &registry, KernelContext &context)
{
	constexpr uint32_t class_nation = 16, class_all = 0, world = 39070;
	registry.add("GetUserGeoID", 1, [&context](ApiCall &call) {
		call.ret(call.u32(0) == class_nation ? context.locale_settings->region() : call.u32(0) == 14 ? world : UINT32_MAX);
	});
	registry.add("SetUserGeoID", 1, [&context](ApiCall &call) {
		if (!region_numbered(call.u32(0))) {
			call.fail(error_invalid_parameter);
			return;
		}
		context.locale_settings->set_region(call.u32(0));
		call.ret(1);
	});
	registry.add("GetUserDefaultGeoName", 2, [&context](ApiCall &call) {
		const auto *region = region_numbered(context.locale_settings->region());
		answer_text(call, region ? region->two : u"001", call[0], call.i32(1));
	});
	registry.add("SetUserGeoName", 1, [&context](ApiCall &call) {
		const auto *region = call[0] ? region_named(call.wide(call[0], 8)) : nullptr;
		if (!region) {
			call.fail(error_invalid_parameter);
			return;
		}
		context.locale_settings->set_region(region->id);
		call.ret(1);
	});
	const auto geo_info = [](ApiCall &call, bool wide) {
		const auto *region = region_numbered(call.u32(0));
		const auto text = region ? region_text(*region, call.u32(1)) : std::nullopt;
		if (!text) {
			call.fail(region ? error_invalid_flags : error_invalid_parameter);
			return;
		}
		if (wide) {
			answer_text(call, *text, call[2], call[2] ? call.i32(3) : 0);
			return;
		}
		const auto narrow = to_ansi(*text, system_ansi_page());
		if (call[2] && call.i32(3) > 0) {
			if (size_t(call.i32(3)) <= narrow.size()) {
				call.fail(error_insufficient_buffer);
				return;
			}
			call.put_narrow(call[2], narrow, size_t(call.i32(3)));
		}
		call.ret(narrow.size() + 1);
	};
	registry.add("GetGeoInfoW", 5, [geo_info](ApiCall &call) { geo_info(call, true); });
	registry.add("GetGeoInfoA", 5, [geo_info](ApiCall &call) { geo_info(call, false); });
	registry.add("GetGeoInfoEx", 4, [](ApiCall &call) {
		const auto *region = call[0] ? region_named(call.wide(call[0], 8)) : nullptr;
		const auto text = region ? region_text(*region, call.u32(1)) : std::nullopt;
		if (!text) {
			call.fail(region ? error_invalid_flags : error_invalid_parameter);
			return;
		}
		answer_text(call, *text, call[2], call[2] ? call.i32(3) : 0);
	});
	// EnumSystemGeoID(class, parent, routine), which hears the number of each nation; the regions they are grouped in are not told apart.
	registry.add("EnumSystemGeoID", 3, [&context](ApiCall &call) {
		if (!call[2]) {
			call.fail(error_invalid_parameter);
			return;
		}
		if (call.u32(0) != class_nation && call.u32(0) != class_all) {
			call.fail(error_invalid_flags);
			return;
		}
		for (const auto &region : geo_regions) {
			const auto result = context.call(call[2], std::vector<uint64_t>{region.id});
			if (result.stop != NativeStop::returned)
				throw result;
			if (!uint32_t(result.value))
				break;
		}
		call.ret(1);
	});
	// EnumSystemGeoNames(class, routine, parameter).
	registry.add("EnumSystemGeoNames", 3, [&context](ApiCall &call) {
		if (!call[1] || (call.u32(0) != class_nation && call.u32(0) != class_all)) {
			call.fail(call[1] ? error_invalid_flags : error_invalid_parameter);
			return;
		}
		std::vector<EnumeratedText> names;
		for (const auto &region : geo_regions)
			names.push_back({std::u16string(region.two), {call[2]}});
		enumerate_texts(context, call, call[1], names, true, 0);
	});
}

}

std::optional<Locale> locale_argument(ApiCall &call, size_t index, bool by_name)
{
	if (!by_name)
		return find_locale(call.u32(index));
	return call[index] ? find_locale(call.wide(call[index], 86)) : user_locale();
}

std::u16string locale_answer(KernelContext &context, const Locale &locale, uint32_t kind, uint32_t flags)
{
	const auto text = flags & locale_no_user_override ? locale_text(locale, kind) : context.locale_settings->text(locale, kind);
	return text.value_or(u"");
}

uint32_t narrow_page(const Locale &locale, uint32_t flags)
{
	const uint32_t own = flags & locale_use_system_page ? 0 : locale_number(locale_text(locale, 0x1004).value_or(u""));
	return own ? own : system_ansi_page();
}

void enumerate_texts(KernelContext &context, ApiCall &call, uint64_t routine, const std::vector<EnumeratedText> &texts, bool wide, uint32_t page)
{
	if (!routine) {
		call.fail(error_invalid_parameter);
		return;
	}
	for (const auto &[value, extra] : texts) {
		std::vector<uint8_t> bytes((value.size() + 1) * 2);
		if (wide) {
			std::memcpy(bytes.data(), value.data(), value.size() * 2);
		} else {
			const auto narrow = to_ansi(value, page);
			bytes.assign(narrow.begin(), narrow.end());
			bytes.push_back(0);
		}
		const uint64_t text = context.allocator.allocate(bytes.size());
		if (!text) {
			call.fail(8);
			return;
		}
		call.write(text, bytes);
		std::vector<uint64_t> arguments{text};
		arguments.insert(arguments.end(), extra.begin(), extra.end());
		const auto result = context.call(routine, arguments);
		if (result.stop != NativeStop::returned)
			throw result;
		context.allocator.release(text);
		if (!uint32_t(result.value))
			break;
	}
	call.ret(1);
}

void register_locale_api(ApiRegistry &registry, KernelContext &context)
{
	register_names(registry, context);
	register_calendars(registry, context);
	register_dates(registry, context);
	register_interface_languages(registry, context);
	register_regions(registry, context);
}

// The table of the user's locale (see locales.h), whose first text is its name and whose second number is its own.
std::vector<uint8_t> locale_table(LocaleSettings &settings)
{
	const auto &locale = user_locale();
	std::vector<uint8_t> table(locale_table_entries * 8, 0xff);
	std::u16string pool = locale.name + u'\0';
	for (uint32_t index = 0; index < locale_table_entries; ++index) {
		const uint32_t kind = index < 0x80 ? index : 0x1000 + index - 0x80;
		const auto text = kind == font_signature ? std::nullopt : settings.text(locale, kind);
		if (!text)
			continue;
		const uint16_t offset = uint16_t(pool.size()), length = uint16_t(text->size());
		const uint32_t number = is_number(kind) ? number_of(*text, kind) : UINT32_MAX;
		std::memcpy(table.data() + index * 8, &offset, 2);
		std::memcpy(table.data() + index * 8 + 2, &length, 2);
		std::memcpy(table.data() + index * 8 + 4, &number, 4);
		pool += *text;
		pool += u'\0';
	}
	const size_t start = table.size();
	table.resize(start + pool.size() * 2);
	std::memcpy(table.data() + start, pool.data(), pool.size() * 2);
	return table;
}

}
