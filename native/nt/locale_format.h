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

// The Gregorian calendar of en-US, the one calendar the locale has: each kind of calendar data with every value Windows lists for
// it, the preferred one first. The flags above the kind (no user override, ANSI code page, number, genitive names) are set aside.
std::vector<std::u16string> calendar_values(uint32_t type);

}
