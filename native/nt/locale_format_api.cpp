#include "kernel_context.h"
#include "locale_format.h"
#include "text.h"

#include <cstring>
#include <string>
#include <utility>
#include <vector>

// The numbers, amounts of money and lists of the one locale, en-US: GetNumberFormat, GetCurrencyFormat and the Enum functions.

namespace raven {

namespace {

constexpr uint32_t ansi_page = 1252;

// NUMBERFMT and CURRENCYFMT: whole numbers, then the separators as pointers, the orders, and in the second the currency's symbol.
struct FormatFields {
	NumberFormat number;
	uint32_t negative_order, positive_order = 0;
	std::u16string symbol = u"$";
};

std::u16string text_at(ApiCall &call, uint64_t address, bool wide, size_t limit = 32768)
{
	return wide ? call.wide(address, limit) : from_ansi(call.narrow(address, limit), ansi_page);
}

FormatFields read_fields(ApiCall &call, uint64_t address, bool wide, bool currency)
{
	FormatFields fields;
	const size_t width = call.pointer_width(), strings = width == 8 ? 16 : 12, orders = strings + 2 * width;
	fields.number.digits = call.load<uint32_t>(address);
	fields.number.leading_zero = call.load<uint32_t>(address + 4);
	fields.number.grouping = call.load<uint32_t>(address + 8);
	fields.number.decimal = text_at(call, call.load_pointer(address + strings), wide, 4);
	fields.number.thousand = text_at(call, call.load_pointer(address + strings + width), wide, 4);
	fields.negative_order = call.load<uint32_t>(address + orders);
	if (currency) {
		fields.positive_order = call.load<uint32_t>(address + orders + 4);
		fields.symbol = text_at(call, call.load_pointer(address + orders + 8), wide, 13);
	}
	return fields;
}

// Function(locale, flags, value, format, buffer, capacity): the characters written with the null, or the ones needed without a capacity.
void write_formatted(ApiCall &call, bool wide, bool currency)
{
	FormatFields fields{.number = {}, .negative_order = currency ? 0U : 1U};
	const int32_t capacity = call.i32(5);
	if (capacity < 0 || !call[2] || (capacity && !call[4])) {
		call.fail(87);
		return;
	}
	if (call[3]) {
		if (call.u32(1) & 0x7fffffff) {
			call.fail(1004);
			return;
		}
		fields = read_fields(call, call[3], wide, currency);
		if (fields.number.digits > 9 || fields.number.leading_zero > 1 || (fields.number.grouping > 9 && fields.number.grouping != 32) ||
			fields.negative_order > (currency ? 15U : 4U) || fields.positive_order > 3) {
			call.fail(87);
			return;
		}
	}
	const auto amount = format_number(text_at(call, call[2], wide), fields.number);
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
	const auto narrow = wide ? std::string() : to_ansi(text, ansi_page);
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
