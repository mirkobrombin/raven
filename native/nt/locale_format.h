#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// How a number or an amount of money is written, as NUMBERFMT and CURRENCYFMT say it; the defaults are those of en-US.
struct NumberFormat {
	uint32_t digits = 2, leading_zero = 1, grouping = 3;
	std::u16string decimal = u".", thousand = u",";
};

struct FormattedNumber {
	bool negative = false;
	std::u16string text;
};

// The digits of a plain number ("-1234.5") laid out without its sign; a zero has none. Nothing for a text that is no number.
std::optional<FormattedNumber> format_number(std::u16string_view value, const NumberFormat &format);

// Puts a laid out amount and the symbol of its currency together in one of the orders of LOCALE_INEGCURR or LOCALE_ICURRENCY.
std::u16string format_currency(const FormattedNumber &amount, std::u16string_view symbol, uint32_t negative_order, uint32_t positive_order);

// The groups of digits LOCALE_SGROUPING names, as NUMBERFMT counts them: "3;0" is 3 and "3;2;0" is 32.
uint32_t grouping_of(std::u16string_view text);

struct KernelContext;
struct Locale;
// Each kind of calendar data with every value there is for it, the preferred one first; nothing for a calendar the locale does not have or
// for an unknown kind. A calendar of UINT32_MAX is any, the locale's own; the flags above the kind (no user override, ANSI code page,
// number, genitive names) are set aside but for the first.
std::vector<std::u16string> calendar_values(KernelContext &context, const Locale &locale, uint32_t calendar, uint32_t type);

}
