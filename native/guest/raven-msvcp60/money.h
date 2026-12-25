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
