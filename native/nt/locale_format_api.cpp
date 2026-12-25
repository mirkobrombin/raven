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
	if (!routine) {
		call.fail(87);
		return;
	}
	for (const auto &value : values) {
		std::vector<uint8_t> bytes((value.size() + 1) * 2);
		if (wide) {
			std::memcpy(bytes.data(), value.data(), value.size() * 2);
		} else {
			const auto narrow = to_ansi(value, ansi_page);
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

// DATE_SHORTDATE, DATE_LONGDATE, DATE_YEARMONTH or DATE_MONTHDAY as the kind of calendar data that lists its formats.
uint32_t date_kind(uint32_t flags) { return flags & 2 ? 6 : flags & 8 ? 0x2f : flags & 0x80 ? 0x38 : 5; }

// The long time formats, or without seconds (TIME_NOSECONDS) the short ones.
std::vector<std::u16string> time_formats(uint32_t flags)
{
	return flags & 2 ? std::vector<std::u16string>{u"h:mm tt", u"hh:mm tt", u"H:mm", u"HH:mm"} :
		std::vector<std::u16string>{u"h:mm:ss tt", u"hh:mm:ss tt", u"H:mm:ss", u"HH:mm:ss"};
}

// The values of a kind for the Gregorian calendar or for every calendar (ENUM_ALL_CALENDARS); another calendar has none.
std::vector<std::u16string> calendar_list(uint32_t calendar, uint32_t type)
{
	return calendar == 1 || calendar == UINT32_MAX ? calendar_values(type) : std::vector<std::u16string>{};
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
			enumerate(context, call, call[0], {call.u32(1) & 8 ? u"en-US" : u"0409"}, wide, {call[2]});
		});
		add("EnumSystemLocales", 2, [&context, wide](ApiCall &call) { enumerate(context, call, call[0], {u"00000409"}, wide, {}); });
		add("EnumSystemCodePages", 2, [&context, wide](ApiCall &call) {
			enumerate(context, call, call[0], {u"437", u"850", u"1200", u"1201", u"1252", u"20127", u"28591", u"65001"}, wide, {});
		});
		// Function(routine, locale, calendar, type), where the Ex form tells the routine the calendar of each value.
		add("EnumCalendarInfo", 4, [&context, wide](ApiCall &call) {
			enumerate(context, call, call[0], calendar_list(call.u32(2), call.u32(3)), wide, {});
		});
		add("EnumCalendarInfoEx", 4, [&context, wide](ApiCall &call) {
			enumerate(context, call, call[0], calendar_list(call.u32(2), call.u32(3)), wide, {1});
		});
		add("EnumDateFormats", 3, [&context, wide](ApiCall &call) {
			enumerate(context, call, call[0], calendar_values(date_kind(call.u32(2))), wide, {});
		});
		add("EnumDateFormatsEx", 3, [&context, wide](ApiCall &call) {
			enumerate(context, call, call[0], calendar_values(date_kind(call.u32(2))), wide, {1});
		});
		add("EnumTimeFormats", 3, [&context, wide](ApiCall &call) { enumerate(context, call, call[0], time_formats(call.u32(2)), wide, {}); });
	}
	// EnumCalendarInfoExEx(routine, locale, calendar, reserved, type, parameter), EnumDateFormatsExEx and EnumTimeFormatsEx(routine, locale,
	// flags, parameter) name the locale instead of numbering it.
	registry.add("EnumCalendarInfoExEx", 6, [&context](ApiCall &call) {
		enumerate(context, call, call[0], calendar_list(call.u32(2), call.u32(4)), true, {1, 0, call[5]});
	});
	registry.add("EnumDateFormatsExEx", 4, [&context](ApiCall &call) {
		enumerate(context, call, call[0], calendar_values(date_kind(call.u32(2))), true, {1, call[3]});
	});
	registry.add("EnumTimeFormatsEx", 4, [&context](ApiCall &call) {
		enumerate(context, call, call[0], time_formats(call.u32(2)), true, {call[3]});
	});
	registry.add("EnumSystemLocalesEx", 4, [&context](ApiCall &call) {
		if (!call[0] || call[3]) {
			call.fail(87);
			return;
		}
		const uint32_t flags = call.u32(1);
		if (flags & ~0x3fU) {
			call.fail(1004);
			return;
		}
		// The locale data contains en-US only: a built-in specific locale, without custom or alternate-sort data.
		if (((flags & 0xf) && !(flags & 1)) || ((flags & 0x30) && !(flags & 0x20))) {
			call.ret(1);
			return;
		}
		enumerate(context, call, call[0], {u"en-US"}, true, {0x21, call[2]});
	});
}

void register_locale_format_api(ApiRegistry &registry, KernelContext &context)
{
	// The locale is a number in the W and A forms and a name in the Ex one; either way it is the one there is.
	for (const bool currency : {false, true}) {
		const std::string name = currency ? "GetCurrencyFormat" : "GetNumberFormat";
		registry.add(name + "W", 6, [currency](ApiCall &call) { write_formatted(call, true, currency); });
		registry.add(name + "Ex", 6, [currency](ApiCall &call) { write_formatted(call, true, currency); });
		registry.add(name + "A", 6, [currency](ApiCall &call) { write_formatted(call, false, currency); });
	}
	register_locale_lists(registry, context);
}

}
