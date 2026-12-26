/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Amounts of money, days and hours as text, in the C++ library of Visual C++ 6. */
#pragma once
#include "numbers.h"

namespace std {

class EXPORT money_base : public locale::facet {
public:
	enum part { symbol = '$', sign = '+', space = ' ', value = 'v', none = 'x' };
	struct pattern {
		char field[4];
	};
	explicit money_base(size_t references = 0) : facet(references) {}
	~money_base() {}
};

template <class E>
class EXPORT _Mpunct : public money_base {
public:
	typedef basic_string<E> text;
	_Mpunct(size_t references, bool intl) : money_base(references), intl_(intl) { _Init(_Locinfo()); }
	_Mpunct(const _Locinfo &from, size_t references, bool intl) : money_base(references), intl_(intl) { _Init(from); }
	E decimal_point() const { return do_decimal_point(); }
	E thousands_sep() const { return do_thousands_sep(); }
	string grouping() const { return do_grouping(); }
	text curr_symbol() const { return do_curr_symbol(); }
	text positive_sign() const { return do_positive_sign(); }
	text negative_sign() const { return do_negative_sign(); }
	int frac_digits() const { return do_frac_digits(); }
	pattern pos_format() const { return do_pos_format(); }
	pattern neg_format() const { return do_neg_format(); }
	static size_t __cdecl _Getcat() { return locale::monetary; }
	virtual ~_Mpunct()
	{
		operator delete(const_cast<char *>(grouping_));
		operator delete(const_cast<E *>(symbol_));
		operator delete(const_cast<E *>(plus_));
		operator delete(const_cast<E *>(minus_));
	}

protected:
	void _Init(const _Locinfo &from)
	{
		const lconv *const how = from._Getlconv();
		grouping_ = raven_copy<char>(how->mon_grouping);
		raven_widen(&point_, how->mon_decimal_point, 1);
		raven_widen(&separator_, how->mon_thousands_sep, 1);
		symbol_ = raven_copy<E>(intl_ ? how->int_curr_symbol : how->currency_symbol);
		plus_ = raven_copy<E>(how->positive_sign);
		minus_ = raven_copy<E>(*how->negative_sign ? how->negative_sign : "-");
		digits_ = intl_ ? how->int_frac_digits : how->frac_digits;
		if (digits_ < 0 || digits_ == 127)
			digits_ = 0;
		_Makpat(positive_, how->p_sep_by_space, how->p_cs_precedes, how->p_sign_posn);
		_Makpat(negative_, how->n_sep_by_space, how->n_cs_precedes, how->n_sign_posn);
	}
	virtual E do_decimal_point() const { return point_; }
	virtual E do_thousands_sep() const { return separator_; }
	virtual string do_grouping() const { return string(grouping_); }
	virtual text do_curr_symbol() const { return text(symbol_); }
	virtual text do_positive_sign() const { return text(plus_); }
	virtual text do_negative_sign() const { return text(minus_); }
	virtual int do_frac_digits() const { return digits_; }
	virtual pattern do_pos_format() const { return positive_; }
	virtual pattern do_neg_format() const { return negative_; }

private:
	void _Makpat(pattern &to, char spaced, char symbol_first, char sign_place)
	{
		static const char before[5][5] = { "+$vx", "+$vx", "$v+x", "+$vx", "$+vx" }, after[5][5] = { "+v$x", "+v$x", "v$+x", "v+$x", "v$+x" };
		if (symbol_first < 0 || symbol_first == 127 || sign_place < 0 || sign_place > 4) {
			memcpy(to.field, "$+vx", 4);
			return;
		}
		memcpy(to.field, (symbol_first ? before : after)[int(sign_place)], 4);
		if (spaced != 1)
			return;
		/* The space goes between the symbol and the amount. */
		for (int at = 1; at < 3; ++at)
			if (to.field[at] == (symbol_first ? 'v' : '$')) {
				for (int from = 3; from > at; --from)
					to.field[from] = to.field[from - 1];
				to.field[at] = ' ';
				break;
			}
	}
	const char *grouping_;
	E point_, separator_;
	const E *symbol_, *plus_, *minus_;
	int digits_;
	pattern positive_, negative_;
	bool intl_;
};

template <class E, bool INTL = false>
class EXPORT moneypunct : public _Mpunct<E> {
public:
	static const bool intl;
	static locale::id id;
	explicit moneypunct(size_t references = 0) : _Mpunct<E>(references, INTL) {}
	moneypunct(const _Locinfo &from, size_t references = 0) : _Mpunct<E>(from, references, INTL) {}
	static size_t __cdecl _Getcat() { return locale::monetary; }
	virtual ~moneypunct() {}
};
template <class E, bool INTL>
const bool moneypunct<E, INTL>::intl = INTL;

template <class E>
const _Mpunct<E> &raven_money(const ios_base &how, bool intl)
{
	return intl ? static_cast<const _Mpunct<E> &>(use_facet<moneypunct<E, true>>(how.getloc())) : use_facet<moneypunct<E, false>>(how.getloc());
}

template <class E, class II = istreambuf_iterator<E>>
class EXPORT money_get : public locale::facet {
public:
	typedef basic_string<E> text;
	static locale::id id;
	explicit money_get(size_t references = 0) : facet(references) {}
	money_get(const _Locinfo &from, size_t references = 0) : facet(references) { _Init(from); }
	II get(II first, II last, bool intl, ios_base &how, int &state, long double &value) const { return do_get(first, last, intl, how, state, value); }
	II get(II first, II last, bool intl, ios_base &how, int &state, text &value) const { return do_get(first, last, intl, how, state, value); }
	static size_t __cdecl _Getcat() { return locale::monetary; }
	virtual ~money_get() {}

protected:
	void _Init(const _Locinfo &) {}
	virtual II do_get(II first, II last, bool intl, ios_base &how, int &state, long double &value) const
	{
		const string digits = raven_digits(first, last, intl, how);
		if (first == last)
			state |= ios_base::eofbit;
		char *end;
		*_errno() = 0;
		const double read = strtod(digits.c_str(), &end);
		if (end == digits.c_str() || *_errno())
			state |= ios_base::failbit;
		else
			value = read;
		return first;
	}
	virtual II do_get(II first, II last, bool intl, ios_base &how, int &state, text &value) const
	{
		const string digits = raven_digits(first, last, intl, how);
		if (first == last)
			state |= ios_base::eofbit;
		if (!digits.size()) {
			state |= ios_base::failbit;
			return first;
		}
		value = raven_text(digits, how);
		return first;
	}

private:
	static bool matches(II &first, II &last, const text &wanted, size_t from = 0)
	{
		for (; from < wanted.size() && first != last && *first == wanted[from]; ++first)
			++from;
		return from == wanted.size();
	}
	static text raven_text(const string &digits, ios_base &how)
	{
		text made;
		const ctype<E> &letters = use_facet<ctype<E>>(how.getloc());
		for (size_t at = 0; at < digits.size(); ++at)
			made.append(1, letters.widen(digits[at]));
		return made;
	}
	text _Getmfld(II &first, II &last, bool intl, ios_base &how) const { return raven_text(raven_digits(first, last, intl, how), how); }
	/* The digits of an amount in its smallest unit, with a minus before those below zero; empty when it is no amount. */
	string raven_digits(II &first, II &last, bool intl, ios_base &how) const
	{
		const _Mpunct<E> &marks = raven_money<E>(how, intl);
		const ctype<E> &letters = use_facet<ctype<E>>(how.getloc());
		const money_base::pattern order = marks.neg_format();
		const text symbol = marks.curr_symbol(), plus = marks.positive_sign(), minus = marks.negative_sign();
		const string rule = marks.grouping();
		text sign;
		bool negative = false, bad = false;
		string digits;
		for (int part = 0; part < 4 && !bad; ++part)
			switch (order.field[part]) {
			case '$':
				if (how.flags() & ios_base::showbase)
					bad = !matches(first, last, symbol);
				else if (symbol.size() && first != last && *first == symbol[0])
					bad = !matches(first, last, symbol);
				break;
			case '+':
				if (plus.size() && first != last && *first == plus[0]) {
					++first;
					sign = plus;
				} else if (minus.size() && first != last && *first == minus[0]) {
					++first;
					sign = minus;
					negative = true;
				} else if (!minus.size() && plus.size())
					negative = true;
				else if (plus.size() && minus.size())
					bad = true;
				break;
			case 'v': {
				int fraction = marks.frac_digits();
				string groups(1, '\0');
				const E separator = rule.size() ? marks.thousands_sep() : E(0);
				for (; first != last; ++first) {
					const E letter = *first;
					if (letters.is(ctype_base::digit, letter)) {
						digits.append(1, letters.narrow(letter));
						if (groups[groups.size() - 1] != 127)
							++groups[groups.size() - 1];
					} else if (separator && letter == separator && groups[groups.size() - 1])
						groups.append(1, '\0');
					else
						break;
				}
				bad = groups.size() > 1 && !groups[groups.size() - 1];
				if (!digits.size() || bad) {
					bad = true;
					break;
				}
				if (fraction > 0 && first != last && *first == marks.decimal_point()) {
					for (++first; fraction && first != last && letters.is(ctype_base::digit, *first); --fraction, ++first)
						digits.append(1, letters.narrow(*first));
					bad = fraction != 0;
				} else
					digits.append(fraction, '0');
				const size_t begin = digits.find_first_not_of('0');
				digits.erase(0, begin == string::npos ? digits.size() - 1 : begin);
				break;
			}
			case ' ':
				if (first == last || !letters.is(ctype_base::space, *first)) {
					bad = true;
					break;
				}
			case 'x':
				if (part < 3)
					while (first != last && letters.is(ctype_base::space, *first))
						++first;
				break;
			}
		if (!bad && sign.size() > 1)
			bad = !matches(first, last, sign, 1);
		if (bad)
			return string();
		if (negative)
			digits.insert(size_t(0), 1, '-');
		return digits;
	}
};

template <class E, class OI = ostreambuf_iterator<E>>
class EXPORT money_put : public locale::facet {
public:
	typedef basic_string<E> text;
	static locale::id id;
	explicit money_put(size_t references = 0) : facet(references) {}
	money_put(const _Locinfo &from, size_t references = 0) : facet(references) { _Init(from); }
	OI put(OI to, bool intl, ios_base &how, E fill, long double value) const { return do_put(to, intl, how, fill, value); }
	OI put(OI to, bool intl, ios_base &how, E fill, const text &value) const { return do_put(to, intl, how, fill, value); }
	static size_t __cdecl _Getcat() { return locale::monetary; }
	virtual ~money_put() {}

protected:
	void _Init(const _Locinfo &) {}
	virtual OI do_put(OI to, bool intl, ios_base &how, E fill, long double value) const
	{
		const bool negative = value < 0;
		char digits[400];
		const int count = _snprintf(digits, sizeof digits, "%.0f", double(negative ? -value : value));
		text wide(count, E(0));
		raven_widen(wide.begin(), digits, count);
		return _Putmfld(to, intl, how, fill, negative, wide);
	}
	virtual OI do_put(OI to, bool intl, ios_base &how, E fill, const text &value) const
	{
		const ctype<E> &letters = use_facet<ctype<E>>(how.getloc());
		const bool negative = value.size() && letters.narrow(value[0]) == '-';
		size_t end = negative;
		while (end < value.size() && letters.is(ctype_base::digit, value[end]))
			++end;
		return _Putmfld(to, intl, how, fill, negative, value.substr(negative, end - negative));
	}

private:
	static OI __cdecl _Put(OI to, const E *from, size_t count)
	{
		for (; count; --count)
			to.put(*from++);
		return to;
	}
	OI _Putmfld(OI to, bool intl, ios_base &how, E fill, bool negative, text digits) const
	{
		const _Mpunct<E> &marks = raven_money<E>(how, intl);
		const size_t fraction = marks.frac_digits();
		const E zero = E('0');
		const size_t begin = digits.find_first_not_of(zero);
		digits.erase(0, begin == text::npos ? digits.size() : begin);
		if (digits.size() <= fraction)
			digits.insert(size_t(0), fraction + 1 - digits.size(), zero);
		const size_t whole = digits.size() - fraction;
		if (fraction)
			digits.insert(whole, 1, marks.decimal_point());
		const string rule = marks.grouping();
		for (size_t left = whole, place = 0; rule.size() && rule[place] > 0 && rule[place] != 127 && size_t(rule[place]) < left;) {
			left -= rule[place];
			digits.insert(left, 1, marks.thousands_sep());
			if (place + 1 < rule.size())
				++place;
		}
		const money_base::pattern order = negative ? marks.neg_format() : marks.pos_format();
		const text sign = negative ? marks.negative_sign() : marks.positive_sign(),
			symbol = how.flags() & ios_base::showbase ? marks.curr_symbol() : text();
		size_t length = digits.size() + sign.size() + symbol.size();
		for (int part = 0; part < 4; ++part)
			length += order.field[part] == ' ';
		size_t room = how.width() <= 0 || size_t(how.width()) <= length ? 0 : how.width() - length;
		const int side = how.flags() & ios_base::adjustfield;
		if (side != ios_base::left && side != ios_base::internal) {
			to = _Rep(to, fill, room);
			room = 0;
		}
		for (int part = 0; part < 4; ++part)
			switch (order.field[part]) {
			case '$': to = _Put(to, symbol.c_str(), symbol.size()); break;
			case '+': to = _Put(to, sign.c_str(), sign.size() ? 1 : 0); break;
			case 'v': to = _Put(to, digits.c_str(), digits.size()); break;
			case ' ': to = _Rep(to, E(' '), 1);
			case 'x':
				if (side == ios_base::internal) {
					to = _Rep(to, fill, room);
					room = 0;
				}
				break;
			}
		if (sign.size() > 1)
			to = _Put(to, sign.c_str() + 1, sign.size() - 1);
		how.width(0);
		return _Rep(to, fill, room);
	}
	static OI __cdecl _Rep(OI to, E letter, size_t count)
	{
		for (; count; --count)
			to.put(letter);
		return to;
	}
};

class EXPORT time_base : public locale::facet {
public:
	enum dateorder { no_order, dmy, mdy, ymd, ydm };
	explicit time_base(size_t references = 0) : facet(references) {}
	~time_base() {}
};

template <class E, class II = istreambuf_iterator<E>>
class EXPORT time_get : public locale::facet {
public:
	static locale::id id;
	explicit time_get(size_t references = 0) : facet(references) { _Init(_Locinfo()); }
	time_get(const _Locinfo &from, size_t references = 0) : facet(references) { _Init(from); }
	int date_order() const { return do_date_order(); }
	II get_time(II first, II last, ios_base &how, int &state, tm *value) const { return do_get_time(first, last, how, state, value); }
	II get_date(II first, II last, ios_base &how, int &state, tm *value) const { return do_get_date(first, last, how, state, value); }
	II get_weekday(II first, II last, ios_base &how, int &state, tm *value) const { return do_get_weekday(first, last, how, state, value); }
	II get_monthname(II first, II last, ios_base &how, int &state, tm *value) const { return do_get_monthname(first, last, how, state, value); }
	II get_year(II first, II last, ios_base &how, int &state, tm *value) const { return do_get_year(first, last, how, state, value); }
	static size_t __cdecl _Getcat() { return locale::time; }
	virtual ~time_get()
	{
		operator delete(const_cast<E *>(days_));
		operator delete(const_cast<E *>(months_));
	}

protected:
	void _Init(const _Locinfo &from)
	{
		days_ = raven_copy<E>(from._Getdays());
		months_ = raven_copy<E>(from._Getmonths());
	}
	virtual int do_date_order() const { return time_base::mdy; }
	virtual II do_get_time(II first, II last, ios_base &how, int &state, tm *value) const
	{
		const ctype<E> &letters = use_facet<ctype<E>>(how.getloc());
		state |= _Getint(first, last, 0, 23, value->tm_hour);
		if (state || !passes(first, last, letters, ':'))
			state |= ios_base::failbit;
		else {
			state |= _Getint(first, last, 0, 59, value->tm_min);
			if (state || !passes(first, last, letters, ':'))
				state |= ios_base::failbit;
			else
				state |= _Getint(first, last, 0, 59, value->tm_sec);
		}
		return first;
	}
	virtual II do_get_date(II first, II last, ios_base &how, int &state, tm *value) const
	{
		const ctype<E> &letters = use_facet<ctype<E>>(how.getloc());
		if (first != last && letters.is(ctype_base::alpha, *first)) {
			first = get_monthname(first, last, how, state, value);
			passes(first, last, letters, '/');
			if (!state)
				state |= _Getint(first, last, 1, 31, value->tm_mday);
		} else {
			int month = 0;
			state |= _Getint(first, last, 1, 12, month);
			if (!state)
				value->tm_mon = month - 1;
			passes(first, last, letters, '/');
			if (!state)
				state |= _Getint(first, last, 1, 31, value->tm_mday);
		}
		passes(first, last, letters, '/');
		return state & ios_base::failbit ? first : get_year(first, last, how, state, value);
	}
	virtual II do_get_weekday(II first, II last, ios_base &, int &state, tm *value) const
	{
		const int found = raven_choose<E>(first, last, days_);
		if (found < 0)
			state |= ios_base::failbit;
		else
			value->tm_wday = found >> 1;
		return first;
	}
	virtual II do_get_monthname(II first, II last, ios_base &, int &state, tm *value) const
	{
		const int found = raven_choose<E>(first, last, months_);
		if (found < 0)
			state |= ios_base::failbit;
		else
			value->tm_mon = found >> 1;
		return first;
	}
	virtual II do_get_year(II first, II last, ios_base &, int &state, tm *value) const
	{
		int year = 0;
		state |= _Getint(first, last, 0, 2035, year);
		if (!(state & ios_base::failbit)) {
			if (year >= 1900)
				year -= 1900;
			else if (year > 135)
				state |= ios_base::failbit;
			if (!(state & ios_base::failbit))
				value->tm_year = year;
		}
		return first;
	}

private:
	/* Skips one mark between the parts, with the spaces around it. */
	static bool passes(II &first, II &last, const ctype<E> &letters, char mark)
	{
		while (first != last && letters.is(ctype_base::space, *first))
			++first;
		bool seen = false;
		if (first != last) {
			const char letter = letters.narrow(*first);
			if (letter == mark || (mark == '/' && (letter == '-' || letter == ',' || letter == ':'))) {
				++first;
				seen = true;
			}
		}
		while (first != last && letters.is(ctype_base::space, *first))
			++first;
		return seen;
	}
	static int __cdecl _Getint(II &first, II &last, int least, int most, int &value)
	{
		int read = 0, state = 0;
		bool any = false, negative = false;
		if (first != last && (*first == E('+') || *first == E('-'))) {
			negative = *first == E('-');
			++first;
		}
		for (; first != last && *first >= E('0') && *first <= E('9'); ++first) {
			any = true;
			if (read < 100000000)
				read = read * 10 + int(*first - E('0'));
		}
		if (negative)
			read = -read;
		if (first == last)
			state |= ios_base::eofbit;
		if (!any || read < least || read > most)
			state |= ios_base::failbit;
		else
			value = read;
		return state;
	}
	const E *days_, *months_;
};

template <class E, class OI = ostreambuf_iterator<E>>
class EXPORT time_put : public locale::facet {
public:
	static locale::id id;
	explicit time_put(size_t references = 0) : facet(references) { _Init(_Locinfo()); }
	time_put(const _Locinfo &from, size_t references = 0) : facet(references) { _Init(from); }
	OI put(OI to, ios_base &how, const tm *value, const E *format, const E *end) const
	{
		const ctype<E> &letters = use_facet<ctype<E>>(how.getloc());
		while (format != end) {
			char kind;
			if (letters.narrow(*format) != '%' || format + 1 == end)
				to.put(*format++);
			else if ((kind = letters.narrow(*++format)) != '#' || format + 1 == end) {
				to = do_put(to, how, value, kind, '\0');
				++format;
			} else {
				to = do_put(to, how, value, letters.narrow(*++format), kind);
				++format;
			}
		}
		return to;
	}
	OI put(OI to, ios_base &how, const tm *value, char kind, char modifier = 0) const { return do_put(to, how, value, kind, modifier); }
	static size_t __cdecl _Getcat() { return locale::time; }
	virtual ~time_put() {}

protected:
	void _Init(const _Locinfo &from) { names_ = from._Gettnames(); }
	virtual OI do_put(OI to, ios_base &, const tm *value, char kind, char modifier) const
	{
		/* The mark before it keeps a text of no characters from looking like one that did not fit. */
		char format[5] = "!%", text[256];
		if (modifier) {
			format[2] = modifier;
			format[3] = kind;
		} else
			format[2] = kind;
		const size_t count = _Strftime(text, sizeof text, format, value, names_._Getptr());
		for (size_t at = 1; at < count;) {
			wchar_t wide;
			at += raven_letter(text + at, count - at, wide);
			to.put(E(wide));
		}
		return to;
	}

private:
	static size_t raven_letter(const char *text, size_t left, wchar_t &wide)
	{
		if (sizeof(E) == 1) {
			wide = static_cast<unsigned char>(*text);
			return 1;
		}
		const _Cvtvec how = _Getcvt();
		mbstate_t state = 0;
		const int used = _Mbrtowc(&wide, text, left, &state, &how);
		if (used > 0)
			return used;
		wide = static_cast<unsigned char>(*text);
		return 1;
	}
	_Timevec names_;
};

}
