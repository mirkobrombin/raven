#include "kernel_context.h"
#include "locale_arguments.h"
#include "locale_format.h"
#include "nls.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

// The numbers and amounts of money of a locale and the lists of what there is: GetNumberFormat, GetCurrencyFormat and the Enum functions.

namespace raven {

namespace {

// NUMBERFMT and CURRENCYFMT: whole numbers, then the separators as pointers, the orders, and in the second the currency's symbol.
struct FormatFields {
	NumberFormat number;
	uint32_t negative_order = 0, positive_order = 0;
	std::u16string symbol;
};

// The narrow forms take and give text in a code page; zero stands for the wide ones.
std::u16string text_at(ApiCall &call, uint64_t address, uint32_t page, size_t limit = 32768)
{
	return page ? from_ansi(call.narrow(address, limit), page) : call.wide(address, limit);
}

// The way the locale writes them.
FormatFields fields_of(KernelContext &context, const Locale &locale, uint32_t flags, bool currency)
{
	const auto of = [&](uint32_t kind) { return locale_answer(context, locale, kind, flags); };
	const auto number = [&](uint32_t kind) { return locale_number(of(kind)); };
	FormatFields fields;
	fields.number = {number(currency ? 0x19 : 0x11), number(0x12), grouping_of(of(currency ? 0x18 : 0x10)), of(currency ? 0x16 : 0xe), of(currency ? 0x17 : 0xf)};
	fields.negative_order = number(currency ? 0x1c : 0x1010);
	fields.positive_order = number(0x1b);
	fields.symbol = of(0x14);
	return fields;
}

FormatFields read_fields(ApiCall &call, uint64_t address, uint32_t page, bool currency)
{
	FormatFields fields;
	const size_t width = call.pointer_width(), strings = width == 8 ? 16 : 12, orders = strings + 2 * width;
	fields.number.digits = call.load<uint32_t>(address);
	fields.number.leading_zero = call.load<uint32_t>(address + 4);
	fields.number.grouping = call.load<uint32_t>(address + 8);
	fields.number.decimal = text_at(call, call.load_pointer(address + strings), page, 4);
	fields.number.thousand = text_at(call, call.load_pointer(address + strings + width), page, 4);
	fields.negative_order = call.load<uint32_t>(address + orders);
	if (currency) {
		fields.positive_order = call.load<uint32_t>(address + orders + 4);
		fields.symbol = text_at(call, call.load_pointer(address + orders + 8), page, 13);
	}
	return fields;
}

// Function(locale, flags, value, format, buffer, capacity): the characters written with the null, or the ones needed without a capacity. The
// Ex form names the locale.
void write_formatted(KernelContext &context, ApiCall &call, bool wide, bool by_name, bool currency)
{
	const auto locale = locale_argument(call, 0, by_name);
	const uint32_t flags = call.u32(1);
	const int32_t capacity = call.i32(5);
	if (!locale || capacity < 0 || !call[2] || (capacity && !call[4])) {
		call.fail(87);
		return;
	}
	const uint32_t page = wide ? 0 : narrow_page(*locale, flags);
	// A format of the caller's takes no flags, but the narrow forms may name the code page.
	if (flags & ~((wide ? 0 : locale_use_system_page) | (call[3] ? 0 : locale_no_user_override))) {
		call.fail(1004);
		return;
	}
	const auto fields = call[3] ? read_fields(call, call[3], page, currency) : fields_of(context, *locale, flags, currency);
	if (fields.number.digits > 9 || fields.number.leading_zero > 1 || (fields.number.grouping > 9 && fields.number.grouping != 32) ||
		fields.negative_order > (currency ? 15U : 4U) || fields.positive_order > 3) {
		call.fail(87);
		return;
	}
	const auto amount = format_number(text_at(call, call[2], page), fields.number);
	if (!amount) {
		call.fail(87);
		return;
	}
	std::u16string text;
	if (currency) {
		text = format_currency(*amount, fields.symbol, fields.negative_order, fields.positive_order);
	} else if (!amount->negative) {
		text = amount->text;
	} else {
		// The orders of LOCALE_INEGNUMBER.
		static constexpr std::u16string_view before[] = {u"(", u"-", u"- ", u"", u""}, after[] = {u")", u"", u"", u"-", u" -"};
		text = std::u16string(before[fields.negative_order]) + amount->text + std::u16string(after[fields.negative_order]);
	}
	const auto narrow = wide ? std::string() : to_ansi(text, page);
	const size_t needed = (wide ? text.size() : narrow.size()) + 1;
	if (!capacity) {
		call.ret(needed);
		return;
	}
	if (size_t(capacity) < needed) {
		call.fail(122);
		return;
	}
	if (wide)
		call.put_wide(call[4], text, size_t(capacity));
	else
		call.put_narrow(call[4], narrow, size_t(capacity));
	call.ret(needed);
}

std::vector<EnumeratedText> with_extra(const std::vector<std::u16string> &values, const std::vector<uint64_t> &extra)
{
	std::vector<EnumeratedText> texts;
	for (const auto &value : values)
		texts.push_back({value, extra});
	return texts;
}

// DATE_SHORTDATE, DATE_LONGDATE, DATE_YEARMONTH or DATE_MONTHDAY as the kind of calendar data that lists its formats.
uint32_t date_kind(uint32_t flags) { return flags & 2 ? 6 : flags & 8 ? 0x2f : flags & 0x80 ? 0x38 : 5; }

// The locale's own time format and then the usual ones, or without seconds (TIME_NOSECONDS) the short ones.
std::vector<std::u16string> time_formats(KernelContext &context, const Locale &locale, uint32_t flags)
{
	const bool brief = flags & 2, marked = !locale_answer(context, locale, 0x28, flags).empty();
	std::vector<std::u16string> formats{locale_answer(context, locale, brief ? 0x79 : 0x1003, flags)};
	const auto add = [&formats](const char16_t *format) {
		if (std::find(formats.begin(), formats.end(), format) == formats.end())
			formats.emplace_back(format);
	};
	if (marked) {
		add(brief ? u"h:mm tt" : u"h:mm:ss tt");
		add(brief ? u"hh:mm tt" : u"hh:mm:ss tt");
	}
	add(brief ? u"H:mm" : u"H:mm:ss");
	add(brief ? u"HH:mm" : u"HH:mm:ss");
	return formats;
}

// What a list of a locale is asked with: the locale, by number or by name, and the values it has.
template <typename Values>
void enumerate_of(KernelContext &context, ApiCall &call, size_t index, bool by_name, bool wide, const std::vector<uint64_t> &extra, Values values)
{
	const auto locale = locale_argument(call, index, by_name);
	if (!locale) {
		call.fail(87);
		return;
	}
	const std::vector<std::u16string> found = values(*locale);
	enumerate_texts(context, call, call[0], with_extra(found, extra), wide, wide ? 0 : narrow_page(*locale, 0));
}

std::u16string number_text(uint32_t number, int digits)
{
	char text[16];
	std::snprintf(text, sizeof text, "%0*x", digits, number);
	return widen_ascii(text);
}

}

static void register_locale_lists(ApiRegistry &registry, KernelContext &context)
{
	for (const bool wide : {true, false}) {
		const auto add = [&registry, wide](const std::string &name, uint32_t arguments, auto handler) {
			registry.add(name + (wide ? "W" : "A"), arguments, std::move(handler));
		};
		// The one user interface language: by number unless the flags ask for its name.
		add("EnumUILanguages", 3, [&context, wide](ApiCall &call) {
			const auto &language = interface_locale();
			enumerate_texts(context, call, call[0], {{call.u32(1) & 8 ? language.name : number_text(language.id, 4), {call[2]}}}, wide, system_ansi_page());
		});
		add("EnumSystemLocales", 2, [&context, wide](ApiCall &call) {
			std::vector<EnumeratedText> locales;
			for (const auto &locale : known_locales_list(false))
				locales.push_back({number_text(locale.id, 8), {}});
			enumerate_texts(context, call, call[0], locales, wide, system_ansi_page());
		});
		add("EnumSystemCodePages", 2, [&context, wide](ApiCall &call) {
			std::vector<EnumeratedText> pages;
			for (const auto &page : native_code_pages())
				pages.push_back({widen_ascii(std::to_string(page.id)), {}});
			enumerate_texts(context, call, call[0], pages, wide, system_ansi_page());
		});
		// Function(routine, locale, calendar, type), where the Ex form tells the routine the calendar of each value.
		for (const bool told : {false, true}) {
			const std::string name = told ? "Ex" : "";
			add("EnumCalendarInfo" + name, 4, [&context, wide, told](ApiCall &call) {
				const uint32_t calendar = call.u32(2);
				enumerate_of(context, call, 1, false, wide, told ? std::vector<uint64_t>{calendar == UINT32_MAX ? 1 : calendar} : std::vector<uint64_t>(),
					[&](const Locale &locale) { return calendar_values(context, locale, calendar, call.u32(3)); });
			});
			add("EnumDateFormats" + name, 3, [&context, wide, told](ApiCall &call) {
				enumerate_of(context, call, 1, false, wide, told ? std::vector<uint64_t>{1} : std::vector<uint64_t>(),
					[&](const Locale &locale) { return calendar_values(context, locale, 1, date_kind(call.u32(2))); });
			});
		}
		add("EnumTimeFormats", 3, [&context, wide](ApiCall &call) {
			enumerate_of(context, call, 1, false, wide, {}, [&](const Locale &locale) { return time_formats(context, locale, call.u32(2)); });
		});
	}
	// EnumCalendarInfoExEx(routine, locale, calendar, reserved, type, parameter), EnumDateFormatsExEx and EnumTimeFormatsEx(routine, locale,
	// flags, parameter) name the locale instead of numbering it.
	registry.add("EnumCalendarInfoExEx", 6, [&context](ApiCall &call) {
		const uint32_t calendar = call.u32(2);
		enumerate_of(context, call, 1, true, true, {calendar == UINT32_MAX ? 1 : calendar, 0, call[5]},
			[&](const Locale &locale) { return calendar_values(context, locale, calendar, call.u32(4)); });
	});
	registry.add("EnumDateFormatsExEx", 4, [&context](ApiCall &call) {
		enumerate_of(context, call, 1, true, true, {1, call[3]}, [&](const Locale &locale) { return calendar_values(context, locale, 1, date_kind(call.u32(2))); });
	});
	registry.add("EnumTimeFormatsEx", 4, [&context](ApiCall &call) {
		enumerate_of(context, call, 1, true, true, {call[3]}, [&](const Locale &locale) { return time_formats(context, locale, call.u32(2)); });
	});
	registry.add("EnumSystemLocalesEx", 4, [&context](ApiCall &call) {
		if (!call[0] || call[3]) {
			call.fail(87);
			return;
		}
		constexpr uint32_t windows = 1, neutral = 0x10, specific = 0x20;
		const uint32_t flags = call.u32(1);
		if (flags & ~0x3fU) {
			call.fail(1004);
			return;
		}
		// Every locale is one of Windows' own: there are none a user made and no other orders of sorting.
		std::vector<EnumeratedText> locales;
		for (const bool alone : {true, false})
			if ((!(flags & 0xf) || flags & windows) && (!(flags & 0x30) || flags & (alone ? neutral : specific)))
				for (const auto &locale : known_locales_list(alone))
					locales.push_back({locale.name, {windows | (alone ? neutral : specific), call[2]}});
		std::sort(locales.begin(), locales.end(), [](const auto &one, const auto &other) { return one.text < other.text; });
		enumerate_texts(context, call, call[0], locales, true, 0);
	});
}

void register_locale_format_api(ApiRegistry &registry, KernelContext &context)
{
	// The locale is a number in the W and A forms and a name in the Ex one.
	for (const bool currency : {false, true}) {
		const std::string name = currency ? "GetCurrencyFormat" : "GetNumberFormat";
		registry.add(name + "W", 6, [&context, currency](ApiCall &call) { write_formatted(context, call, true, false, currency); });
		registry.add(name + "Ex", 6, [&context, currency](ApiCall &call) { write_formatted(context, call, true, true, currency); });
		registry.add(name + "A", 6, [&context, currency](ApiCall &call) { write_formatted(context, call, false, false, currency); });
	}
	register_locale_lists(registry, context);
}

}
