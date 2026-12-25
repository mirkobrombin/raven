#include "locale_format.h"

#include "kernel_context.h"
#include "locale_arguments.h"
#include "text.h"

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

uint32_t grouping_of(std::u16string_view text)
{
	uint32_t groups = 0;
	for (const auto character : text)
		if (character >= u'1' && character <= u'9')
			groups = groups * 10 + (character - u'0');
	return groups;
}

namespace {

// The text and the ones after it that are not the same.
std::vector<std::u16string> with_others(std::u16string first, std::initializer_list<std::u16string_view> others)
{
	std::vector<std::u16string> values{std::move(first)};
	for (const auto other : others)
		if (std::find(values.begin(), values.end(), other) == values.end())
			values.emplace_back(other);
	return values;
}

constexpr uint32_t gregorian = 1, thai = 7;

// The calendars that count the Gregorian months and days: the localized one, the US English one and those for French, English and French
// in the Middle East and in Arabic letters, and the Buddhist one, whose years alone differ.
bool is_gregorian(uint32_t calendar) { return calendar == gregorian || calendar == 2 || (calendar >= 9 && calendar <= 12); }

}

std::vector<std::u16string> calendar_values(KernelContext &context, const Locale &locale, uint32_t calendar, uint32_t type)
{
	const auto of = [&](uint32_t kind) { return locale_answer(context, locale, kind, type); };
	const uint32_t own = locale_number(of(0x1009));
	if (calendar == UINT32_MAX)
		calendar = own;
	if (!is_gregorian(calendar) && !(calendar == thai && own == thai))
		return {};
	const bool english = (locale.id & 0x3ff) == 9 || locale.id == 0x7f;
	type &= 0xffff;
	// The names of the days start with Monday, as the locale's do.
	if (type >= 7 && type <= 13)
		return {of(0x2a + type - 7)};
	if (type >= 14 && type <= 20)
		return {of(0x31 + type - 14)};
	if (type >= 0x31 && type <= 0x37)
		return {of(0x60 + type - 0x31)};
	// The thirteenth month only other calendars have.
	if (type >= 21 && type <= 33)
		return {type == 33 ? u"" : of(0x38 + type - 21)};
	if (type >= 34 && type <= 46)
		return {type == 46 ? u"" : of(0x44 + type - 34)};
	switch (type) {
	case 1: return {widen_ascii(std::to_string(calendar))};
	case 2: return {calendar == thai ? u"\u0e1e\u0e38\u0e17\u0e18\u0e28\u0e31\u0e01\u0e23\u0e32\u0e0a" : locale_calendar_name(locale)};
	case 3: return {calendar == thai ? u"543" : u"0"};
	case 4: case 0x3b: return {calendar == thai ? u"\u0e1e.\u0e28." : locale_era(locale)};
	case 5: return english ? with_others(of(0x1f), {u"M/d/yyyy", u"M/d/yy", u"MM/dd/yy", u"MM/dd/yyyy", u"yy/MM/dd", u"yyyy-MM-dd", u"dd-MMM-yy"}) :
		with_others(of(0x1f), {u"yyyy-MM-dd"});
	case 6: return english ? with_others(of(0x20), {u"dddd, MMMM d, yyyy", u"MMMM d, yyyy", u"dddd, d MMMM, yyyy", u"d MMMM, yyyy"}) : with_others(of(0x20), {});
	case 0x2f: return {of(0x1006)};
	case 0x30: return {widen_ascii(std::to_string(context.locale_settings->last_short_year() + (calendar == thai ? 543 : 0)))};
	case 0x38: return {of(0x78)};
	case 0x39: case 0x3c: return {english ? u"AD" : locale_era(locale)};
	case 0x3a: return {(english ? u"dddd, " : u"dddd ") + of(0x78)};
	default: return {};
	}
}

}
