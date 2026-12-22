#include "locale_format.h"

#include <algorithm>
#include <iterator>

namespace raven {

std::optional<FormattedNumber> format_number(std::u16string_view value, const NumberFormat &format)
{
	// The value is digits with an optional leading minus and at most one decimal point.
	const bool negative = !value.empty() && value[0] == u'-';
	std::u16string whole, fraction;
	bool point = false;
	for (size_t index = negative ? 1 : 0; index < value.size(); ++index) {
		const auto character = value[index];
		if (character == u'.' && !point)
			point = true;
		else if (character >= u'0' && character <= u'9')
			(point ? fraction : whole).push_back(character);
		else
			return std::nullopt;
	}
	if (whole.empty() && fraction.empty())
		return std::nullopt;
	// Digits past the ones shown round half up into the rest.
	const bool round_up = fraction.size() > format.digits && fraction[format.digits] >= u'5';
	fraction.resize(format.digits, u'0');
	if (round_up) {
		auto number = whole + fraction;
		size_t index = number.size();
		while (index > 0 && number[index - 1] == u'9')
			number[--index] = u'0';
		if (index == 0)
			number.insert(number.begin(), u'1');
		else
			++number[index - 1];
		whole = number.substr(0, number.size() - format.digits);
		fraction = number.substr(number.size() - format.digits);
	}
	whole.erase(0, std::min(whole.find_first_not_of(u'0'), whole.size()));
	std::u16string grouped;
	if (whole.empty()) {
		if (format.leading_zero || !format.digits)
			grouped = u"0";
	} else {
		// Grouping 32 is three digits next to the separator and two in every group beyond.
		size_t size = format.grouping == 32 ? 3 : format.grouping, count = 0;
		for (size_t index = whole.size(); index > 0; --index) {
			if (size && count == size) {
				grouped.insert(0, format.thousand);
				count = 0;
				if (format.grouping == 32)
					size = 2;
			}
			grouped.insert(grouped.begin(), whole[index - 1]);
			++count;
		}
	}
	const std::u16string text = grouped + (format.digits ? format.decimal + fraction : std::u16string());
	return FormattedNumber{negative && (whole + fraction).find_first_not_of(u'0') != std::u16string::npos, text};
}

std::u16string format_currency(const FormattedNumber &amount, std::u16string_view symbol, uint32_t negative_order, uint32_t positive_order)
{
	// The amount stands for the n of a pattern and the symbol for its $.
	static constexpr std::u16string_view negative[] = {u"($n)", u"-$n", u"$-n", u"$n-", u"(n$)", u"-n$", u"n-$", u"n$-", u"-n $", u"-$ n",
		u"n $-", u"$ n-", u"$ -n", u"n- $", u"($ n)", u"(n $)"}, positive[] = {u"$n", u"n$", u"$ n", u"n $"};
	const auto pattern = amount.negative ? negative[std::min<size_t>(negative_order, std::size(negative) - 1)] :
		positive[std::min<size_t>(positive_order, std::size(positive) - 1)];
	std::u16string text;
	for (const char16_t part : pattern)
		if (part == u'n')
			text += amount.text;
		else if (part == u'$')
			text += symbol;
		else
			text += part;
	return text;
}

std::vector<std::u16string> calendar_values(uint32_t type)
{
	static constexpr const char16_t *days[] = {u"Monday", u"Tuesday", u"Wednesday", u"Thursday", u"Friday", u"Saturday", u"Sunday"};
	static constexpr const char16_t *months[] = {u"January", u"February", u"March", u"April", u"May", u"June", u"July", u"August",
		u"September", u"October", u"November", u"December"};
	type &= 0x0fffffff;
	if (type >= 7 && type <= 13)
		return {days[type - 7]};
	if (type >= 14 && type <= 20)
		return {std::u16string(days[type - 14]).substr(0, 3)};
	if (type >= 21 && type <= 33)
		return {type == 33 ? u"" : months[type - 21]};
	if (type >= 34 && type <= 46)
		return {type == 46 ? u"" : std::u16string(months[type - 34]).substr(0, 3)};
	if (type >= 0x31 && type <= 0x37)
		return {std::u16string(days[type - 0x31]).substr(0, 2)};
	switch (type) {
	case 1: return {u"1"};
	case 2: return {u"Gregorian Calendar"};
	case 3: return {u"0"};
	case 4: case 0x3b: return {u"A.D."};
	case 5: return {u"M/d/yyyy", u"M/d/yy", u"MM/dd/yy", u"MM/dd/yyyy", u"yy/MM/dd", u"yyyy-MM-dd", u"dd-MMM-yy"};
	case 6: return {u"dddd, MMMM d, yyyy", u"MMMM d, yyyy", u"dddd, d MMMM, yyyy", u"d MMMM, yyyy"};
	case 0x2f: return {u"MMMM yyyy"};
	case 0x30: return {u"2049"};
	case 0x38: return {u"MMMM d"};
	case 0x39: case 0x3c: return {u"AD"};
	case 0x3a: return {u"dddd, MMMM d"};
	default: return {};
	}
}

}
