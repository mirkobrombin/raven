/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Numbers and truth values as text, in the C++ library of Visual C++ 6. The C library does the conversions, on plain characters; what is
 * here reads the characters, groups the digits, and fills up to the width. */
#pragma once
#include "ios.h"

/* A copy of a text in the characters of a stream, for operator delete. */
void raven_widen(char *to, const char *text, size_t count);
void raven_widen(wchar_t *to, const char *text, size_t count);
template <class E>
E *raven_copy(const char *text)
{
	const size_t count = strlen(text) + 1;
	E *const made = static_cast<E *>(operator new(count * sizeof(E)));
	raven_widen(made, text, count);
	return made;
}

namespace std {

template <class E>
void messages<E>::raven_name(const char *no, const char *yes)
{
	no_ = raven_copy<E>(no);
	yes_ = raven_copy<E>(yes);
}

/* Reads one of several names, which separate each other with the first character of the list. Returns its place, or -1. */
template <class E, class II>
int raven_choose(II &first, II &last, const E *names)
{
	int found = -1;
	size_t matched = 0;
	E seen[64];
	const E mark = names[0];
	for (;; ++matched, ++first) {
		bool more = false;
		int index = -1, complete = -1;
		const bool over = first == last;
		const E letter = over ? E(0) : *first;
		for (const E *name = names; *name;) {
			++index;
			const E *const begin = ++name;
			while (*name && *name != mark)
				++name;
			const size_t length = name - begin;
			if (matched > length)
				continue;
			size_t same = 0;
			while (same < matched && begin[same] == seen[same])
				++same;
			if (same < matched)
				continue;
			if (length == matched && complete < 0)
				complete = index;
			else if (length > matched && !over && begin[matched] == letter)
				more = true;
		}
		if (complete >= 0)
			found = complete;
		else if (matched)
			found = -1;
		if (!more || matched >= 63)
			return found;
		seen[matched] = letter;
	}
}

template <class E>
class EXPORT numpunct : public locale::facet {
public:
	typedef basic_string<E> text;
	static locale::id id;
	explicit numpunct(size_t references = 0) : facet(references) { _Init(_Locinfo()); }
	numpunct(const _Locinfo &from, size_t references = 0) : facet(references) { _Init(from); }
	E decimal_point() const { return do_decimal_point(); }
	E thousands_sep() const { return do_thousands_sep(); }
	string grouping() const { return do_grouping(); }
	text falsename() const { return do_falsename(); }
	text truename() const { return do_truename(); }
	static size_t __cdecl _Getcat() { return locale::numeric; }
	virtual ~numpunct()
	{
		operator delete(const_cast<char *>(grouping_));
		operator delete(const_cast<E *>(false_));
		operator delete(const_cast<E *>(true_));
	}

protected:
	void _Init(const _Locinfo &from)
	{
		const lconv *const how = from._Getlconv();
		grouping_ = raven_copy<char>(how->grouping);
		raven_widen(&point_, how->decimal_point, 1);
		raven_widen(&separator_, how->thousands_sep, 1);
		false_ = raven_copy<E>(from._Getfalse());
		true_ = raven_copy<E>(from._Gettrue());
	}
	virtual E do_decimal_point() const { return point_; }
	virtual E do_thousands_sep() const { return separator_; }
	virtual string do_grouping() const { return string(grouping_); }
	virtual text do_falsename() const { return text(false_); }
	virtual text do_truename() const { return text(true_); }

private:
	const char *grouping_;
	E point_, separator_;
	const E *false_, *true_;
};

enum { MOST_WHOLE = 32, MOST_DIGITS = 36, MOST_EXPONENT = 8, FLOAT_ROOM = MOST_DIGITS + MOST_EXPONENT + 16 };

template <class E, class II = istreambuf_iterator<E>>
class EXPORT num_get : public locale::facet {
public:
	static locale::id id;
	explicit num_get(size_t references = 0) : facet(references) {}
	num_get(const _Locinfo &from, size_t references = 0) : facet(references) { _Init(from); }
#define READS(type) \
	II get(II first, II last, ios_base &how, int &state, type &value) const { return do_get(first, last, how, state, value); }
	READS(bool)
	READS(unsigned short)
	READS(unsigned int)
	READS(long)
	READS(unsigned long)
#ifdef _WIN64
	READS(__int64)
	READS(unsigned __int64)
#endif
	READS(float)
	READS(double)
	READS(long double)
	READS(void *)
#undef READS
	static size_t __cdecl _Getcat() { return locale::numeric; }
	virtual ~num_get() {}

protected:
	void _Init(const _Locinfo &) {}
	virtual II do_get(II first, II last, ios_base &how, int &state, bool &value) const
	{
		if (how.flags() & ios_base::boolalpha) {
			const numpunct<E> &names = use_facet<numpunct<E>>(how.getloc());
			basic_string<E> list(1, E(1));
			list += names.falsename();
			list += E(1);
			list += names.truename();
			const int found = raven_choose<E>(first, last, list.c_str());
			finish(first, last, state, found >= 0);
			if (found >= 0)
				value = found != 0;
			return first;
		}
		unsigned long read;
		if (whole(first, last, how, how.flags() & ios_base::basefield, state, read)) {
			if (read > 1)
				state |= ios_base::failbit;
			else
				value = read != 0;
		}
		return first;
	}
	virtual II do_get(II first, II last, ios_base &how, int &state, unsigned short &value) const
	{
		unsigned long read;
		if (whole(first, last, how, how.flags() & ios_base::basefield, state, read)) {
			/* A minus turns the number around only after its size was looked at. */
			if (read > 0xffff && 0 - read > 0xffff)
				state |= ios_base::failbit;
			else
				value = static_cast<unsigned short>(read);
		}
		return first;
	}
	virtual II do_get(II first, II last, ios_base &how, int &state, unsigned int &value) const
	{
		unsigned long read;
		if (whole(first, last, how, how.flags() & ios_base::basefield, state, read))
			value = read;
		return first;
	}
	virtual II do_get(II first, II last, ios_base &how, int &state, long &value) const
	{
		char field[MOST_WHOLE], *end;
		*_errno() = 0;
		const int base = _Getifld(field, first, last, how.flags() & ios_base::basefield, how.getloc());
		const long read = strtol(field, &end, base);
		const bool good = end != field && !*_errno();
		finish(first, last, state, good);
		if (good)
			value = read;
		return first;
	}
	virtual II do_get(II first, II last, ios_base &how, int &state, unsigned long &value) const
	{
		unsigned long read;
		if (whole(first, last, how, how.flags() & ios_base::basefield, state, read))
			value = read;
		return first;
	}
#ifdef _WIN64
	virtual II do_get(II first, II last, ios_base &how, int &state, __int64 &value) const
	{
		unsigned __int64 read;
		bool negative;
		if (longer(first, last, how, how.flags() & ios_base::basefield, state, read, negative)) {
			if (read > 0x7fffffffffffffffull + negative)
				state |= ios_base::failbit;
			else
				value = __int64(negative ? 0 - read : read);
		}
		return first;
	}
	virtual II do_get(II first, II last, ios_base &how, int &state, unsigned __int64 &value) const
	{
		unsigned __int64 read;
		bool negative;
		if (longer(first, last, how, how.flags() & ios_base::basefield, state, read, negative))
			value = negative ? 0 - read : read;
		return first;
	}
#endif
	virtual II do_get(II first, II last, ios_base &how, int &state, float &value) const
	{
		double read;
		if (real(first, last, how, state, read)) {
			if ((read < 0 ? -read : read) > 3.402823466e+38)
				state |= ios_base::failbit;
			else
				value = float(read);
		}
		return first;
	}
	virtual II do_get(II first, II last, ios_base &how, int &state, double &value) const
	{
		real(first, last, how, state, value);
		return first;
	}
	virtual II do_get(II first, II last, ios_base &how, int &state, long double &value) const
	{
		double read;
		if (real(first, last, how, state, read))
			value = read;
		return first;
	}
	virtual II do_get(II first, II last, ios_base &how, int &state, void *&value) const
	{
#ifdef _WIN64
		unsigned __int64 read;
		bool negative;
		if (longer(first, last, how, ios_base::hex, state, read, negative))
			value = reinterpret_cast<void *>(negative ? 0 - read : read);
		return first;
#else
		unsigned long read;
		if (whole(first, last, how, ios_base::hex, state, read))
			value = reinterpret_cast<void *>(read);
		return first;
#endif
	}

private:
	static void finish(const II &first, const II &last, int &state, bool good)
	{
		if (first == last)
			state |= ios_base::eofbit;
		if (!good)
			state |= ios_base::failbit;
	}
	static bool whole(II &first, II &last, ios_base &how, int bases, int &state, unsigned long &value)
	{
		char field[MOST_WHOLE], *end;
		*_errno() = 0;
		const int base = _Getifld(field, first, last, bases, how.getloc());
		value = strtoul(field, &end, base);
		const bool good = end != field && !*_errno();
		finish(first, last, state, good);
		return good;
	}
#ifdef _WIN64
	static bool longer(II &first, II &last, ios_base &how, int bases, int &state, unsigned __int64 &value, bool &negative)
	{
		char field[MOST_WHOLE];
		const int found = _Getifld(field, first, last, bases, how.getloc());
		const unsigned base = found ? found : 10;
		const char *at = field;
		negative = *at == '-';
		if (*at == '+' || *at == '-')
			++at;
		const char *const digits = at;
		bool over = false;
		value = 0;
		for (; *at; ++at) {
			const unsigned digit = *at <= '9' ? *at - '0' : (*at | 0x20) - 'a' + 10;
			over = over || value > (~0ull - digit) / base;
			value = value * base + digit;
		}
		finish(first, last, state, at != digits && !over);
		return at != digits && !over;
	}
#endif
	static bool real(II &first, II &last, ios_base &how, int &state, double &value)
	{
		char field[FLOAT_ROOM], *end;
		*_errno() = 0;
		_Getffld(field, first, last, how.getloc());
		const double read = strtod(field, &end);
		const bool good = end != field && !*_errno();
		finish(first, last, state, good);
		if (good)
			value = read;
		return good;
	}
	static char plain(const ctype<E> &letters, E letter) { return letters.narrow(letter, '\0'); }
	/* Whether the groups read, the last digits last, are as long as the locale wants them. */
	static bool grouped(const string &rule, const string &groups)
	{
		size_t place = 0;
		for (size_t at = groups.size(); at-- > 1;) {
			const char wanted = rule[place];
			if (wanted <= 0 || wanted == 127 || groups[at] != wanted)
				return false;
			if (place + 1 < rule.size())
				++place;
		}
		const char wanted = rule[place];
		return wanted <= 0 || wanted == 127 || (groups[0] > 0 && groups[0] <= wanted);
	}

	static int __cdecl _Getifld(char *to, II &first, II &last, int bases, const locale &where)
	{
		const ctype<E> &letters = use_facet<ctype<E>>(where);
		const numpunct<E> &marks = use_facet<numpunct<E>>(where);
		const string rule = marks.grouping();
		const E separator = rule.size() ? marks.thousands_sep() : E(0);
		char *const begin = to;
		char letter;
		if (first != last && ((letter = plain(letters, *first)) == '+' || letter == '-')) {
			*to++ = letter;
			++first;
		}
		int base = bases == ios_base::oct ? 8 : bases == ios_base::hex ? 16 : bases ? 10 : 0;
		bool any = false, significant = false;
		if (first != last && plain(letters, *first) == '0') {
			any = true;
			++first;
			if (first != last && ((letter = plain(letters, *first)) == 'x' || letter == 'X') && (!base || base == 16)) {
				base = 16;
				any = false;
				++first;
			} else if (!base)
				base = 8;
		}
		const int digits = !base || base == 10 ? 10 : base == 8 ? 8 : 16;
		string groups(1, char(any));
		for (; first != last; ++first) {
			letter = plain(letters, *first);
			const int digit = letter >= '0' && letter <= '9' ? letter - '0'
				: (letter | 0x20) >= 'a' && (letter | 0x20) <= 'f' ? (letter | 0x20) - 'a' + 10 : 16;
			if (digit < digits) {
				if ((significant || digit) && to < begin + MOST_WHOLE - 1) {
					*to++ = letter;
					significant = true;
				}
				any = true;
				char &group = groups[groups.size() - 1];
				if (group != 127)
					++group;
			} else if (separator && groups[groups.size() - 1] && *first == separator)
				groups.append(1, '\0');
			else
				break;
		}
		if (any && groups.size() > 1 && !grouped(rule, groups))
			any = false;
		if (any && !significant)
			*to++ = '0';
		else if (!any)
			to = begin;
		*to = '\0';
		return base;
	}

	static int __cdecl _Getffld(char *to, II &first, II &last, const locale &where)
	{
		const ctype<E> &letters = use_facet<ctype<E>>(where);
		const numpunct<E> &marks = use_facet<numpunct<E>>(where);
		const string rule = marks.grouping();
		const E separator = rule.size() ? marks.thousands_sep() : E(0), point = marks.decimal_point();
		char *const begin = to;
		char letter;
		if (first != last && ((letter = plain(letters, *first)) == '+' || letter == '-')) {
			*to++ = letter;
			++first;
		}
		bool any = false;
		int significant = 0, scale = 0;
		string groups(1, '\0');
		for (; first != last; ++first) {
			letter = plain(letters, *first);
			if (letter >= '0' && letter <= '9') {
				any = true;
				if (significant >= MOST_DIGITS)
					++scale;
				else if (letter != '0' || significant) {
					*to++ = letter;
					++significant;
				}
				char &group = groups[groups.size() - 1];
				if (group != 127)
					++group;
			} else if (separator && groups[groups.size() - 1] && *first == separator)
				groups.append(1, '\0');
			else
				break;
		}
		if (groups.size() > 1 && !grouped(rule, groups))
			any = false;
		if (first != last && *first == point) {
			++first;
			*to++ = localeconv()->decimal_point[0];
			for (; first != last && (letter = plain(letters, *first)) >= '0' && letter <= '9'; ++first) {
				any = true;
				if (!significant && letter == '0')
					--scale;
				else if (significant < MOST_DIGITS) {
					*to++ = letter;
					++significant;
				}
			}
		}
		if (any && !significant)
			*to++ = '0';
		int exponent = 0;
		if (any && first != last && ((letter = plain(letters, *first)) == 'e' || letter == 'E')) {
			++first;
			bool negative = false;
			any = false;
			if (first != last && ((letter = plain(letters, *first)) == '+' || letter == '-')) {
				negative = letter == '-';
				++first;
			}
			for (; first != last && (letter = plain(letters, *first)) >= '0' && letter <= '9'; ++first) {
				any = true;
				if (exponent < 100000)
					exponent = exponent * 10 + letter - '0';
			}
			if (negative)
				exponent = -exponent;
		}
		if (!any)
			to = begin;
		else if (significant && (exponent += scale))
			to += _snprintf(to, MOST_EXPONENT, "e%d", exponent);
		*to = '\0';
		return 0;
	}
};

template <class E, class OI = ostreambuf_iterator<E>>
class EXPORT num_put : public locale::facet {
public:
	static locale::id id;
	explicit num_put(size_t references = 0) : facet(references) {}
	num_put(const _Locinfo &from, size_t references = 0) : facet(references) { _Init(from); }
#define WRITES(type) \
	OI put(OI to, ios_base &how, E fill, type value) const { return do_put(to, how, fill, value); }
	WRITES(bool)
	WRITES(long)
	WRITES(unsigned long)
#ifdef _WIN64
	WRITES(__int64)
	WRITES(unsigned __int64)
#endif
	WRITES(double)
	WRITES(long double)
	WRITES(const void *)
#undef WRITES
	static size_t __cdecl _Getcat() { return locale::numeric; }
	virtual ~num_put() {}

protected:
	void _Init(const _Locinfo &) {}
	virtual OI do_put(OI to, ios_base &how, E fill, bool value) const
	{
		if (!(how.flags() & ios_base::boolalpha))
			return do_put(to, how, fill, long(value));
		const numpunct<E> &names = use_facet<numpunct<E>>(how.getloc());
		const basic_string<E> name = value ? names.truename() : names.falsename();
		size_t room = padding(how, name.size());
		if ((how.flags() & ios_base::adjustfield) != ios_base::left) {
			to = _Rep(to, fill, room);
			room = 0;
		}
		to = _Put(to, name.c_str(), name.size());
		how.width(0);
		return _Rep(to, fill, room);
	}
	virtual OI do_put(OI to, ios_base &how, E fill, long value) const
	{
		char format[8], text[24];
		const int count = _snprintf(text, sizeof text, _Ifmt(format, 'd', how.flags()), value);
		return _Iput(to, how, fill, text, count);
	}
	virtual OI do_put(OI to, ios_base &how, E fill, unsigned long value) const
	{
		char format[8], text[24];
		const int count = _snprintf(text, sizeof text, _Ifmt(format, 'u', how.flags()), value);
		return _Iput(to, how, fill, text, count);
	}
#ifdef _WIN64
	virtual OI do_put(OI to, ios_base &how, E fill, __int64 value) const { return longer(to, how, fill, value, 'd'); }
	virtual OI do_put(OI to, ios_base &how, E fill, unsigned __int64 value) const { return longer(to, how, fill, value, 'u'); }
#endif
	virtual OI do_put(OI to, ios_base &how, E fill, double value) const { return real(to, how, fill, value, '\0'); }
	virtual OI do_put(OI to, ios_base &how, E fill, long double value) const { return real(to, how, fill, value, 'L'); }
	virtual OI do_put(OI to, ios_base &how, E fill, const void *value) const
	{
		char text[24];
		const int count = _snprintf(text, sizeof text, "%p", value);
		return _Iput(to, how, fill, text, count);
	}

	static char *__cdecl _Ffmt(char *format, char size, int flags)
	{
		char *to = format;
		*to++ = '%';
		if (flags & ios_base::showpos)
			*to++ = '+';
		if (flags & ios_base::showpoint)
			*to++ = '#';
		*to++ = '.';
		*to++ = '*';
		if (size)
			*to++ = size;
		const int kind = flags & ios_base::floatfield;
		*to++ = kind == ios_base::fixed ? 'f' : kind == ios_base::scientific ? (flags & ios_base::uppercase ? 'E' : 'e')
			: flags & ios_base::uppercase ? 'G' : 'g';
		*to = '\0';
		return format;
	}
	static OI __cdecl _Fput(OI to, ios_base &how, E fill, const char *text, size_t zeros, size_t count)
	{
		size_t room = padding(how, zeros + count);
		const int side = how.flags() & ios_base::adjustfield;
		if (side == ios_base::internal && count && (*text == '+' || *text == '-')) {
			to = _Putc(to, text++, 1);
			--count;
		}
		if (side != ios_base::left) {
			to = _Rep(to, fill, room);
			room = 0;
		}
		const char *const point = static_cast<const char *>(memchr(text, localeconv()->decimal_point[0], count));
		if (point) {
			const size_t whole = point - text;
			to = _Putc(to, text, whole);
			to = _Rep(to, raven_letter('0'), zeros);
			to = _Rep(to, use_facet<numpunct<E>>(how.getloc()).decimal_point(), 1);
			text += whole + 1;
			count -= whole + 1;
			zeros = 0;
		}
		const char *exponent = static_cast<const char *>(memchr(text, 'e', count));
		if (!exponent)
			exponent = static_cast<const char *>(memchr(text, 'E', count));
		if (exponent) {
			to = _Putc(to, text, exponent - text);
			to = _Rep(to, raven_letter('0'), zeros);
			count -= exponent - text;
			text = exponent;
			zeros = 0;
		}
		to = _Putc(to, text, count);
		to = _Rep(to, raven_letter('0'), zeros);
		how.width(0);
		return _Rep(to, fill, room);
	}
	static char *__cdecl _Ifmt(char *format, char kind, int flags)
	{
		char *to = format;
		*to++ = '%';
		if (flags & ios_base::showpos)
			*to++ = '+';
		if (flags & ios_base::showbase)
			*to++ = '#';
		*to++ = 'l';
		const int base = flags & ios_base::basefield;
		*to++ = base == ios_base::oct ? 'o' : base != ios_base::hex ? kind : flags & ios_base::uppercase ? 'X' : 'x';
		*to = '\0';
		return format;
	}
#ifdef _WIN64
	/* The same for a kind that says how long the number is. */
	static char *__cdecl _Ifmt(char *format, const char *kind, int flags)
	{
		char *to = format;
		*to++ = '%';
		if (flags & ios_base::showpos)
			*to++ = '+';
		if (flags & ios_base::showbase)
			*to++ = '#';
		while (kind[1])
			*to++ = *kind++;
		const int base = flags & ios_base::basefield;
		*to++ = base == ios_base::oct ? 'o' : base != ios_base::hex ? *kind : flags & ios_base::uppercase ? 'X' : 'x';
		*to = '\0';
		return format;
	}
#endif
	static OI __cdecl _Iput(OI to, ios_base &how, E fill, char *text, size_t count)
	{
		const size_t prefix = *text == '+' || *text == '-' ? 1 : *text == '0' && (text[1] == 'x' || text[1] == 'X') ? 2 : 0;
		const numpunct<E> &marks = use_facet<numpunct<E>>(how.getloc());
		const string rule = marks.grouping();
		/* Which digits a separator follows, counted from the end. */
		bool after[24] = {};
		size_t separators = 0;
		if (rule.size() && rule[0] != 127 && rule[0] > 0) {
			size_t left = count - prefix, place = 0;
			while (rule[place] != 127 && rule[place] > 0 && size_t(rule[place]) < left) {
				left -= rule[place];
				after[prefix + left - 1] = true;
				++separators;
				if (place + 1 < rule.size())
					++place;
			}
		}
		size_t room = padding(how, count + separators);
		const int side = how.flags() & ios_base::adjustfield;
		size_t at = 0;
		if (side == ios_base::internal) {
			to = _Putc(to, text, prefix);
			at = prefix;
		}
		if (side != ios_base::left) {
			to = _Rep(to, fill, room);
			room = 0;
		}
		for (; at < count; ++at) {
			to = _Putc(to, text + at, 1);
			if (after[at])
				to = _Rep(to, marks.thousands_sep(), 1);
		}
		how.width(0);
		return _Rep(to, fill, room);
	}
	static OI __cdecl _Put(OI to, const E *text, size_t count)
	{
		for (; count; --count)
			to.put(*text++);
		return to;
	}
	static OI __cdecl _Putc(OI to, const char *text, size_t count)
	{
		for (; count; --count)
			to.put(raven_letter(*text++));
		return to;
	}
	static OI __cdecl _Rep(OI to, E letter, size_t count)
	{
		for (; count; --count)
			to.put(letter);
		return to;
	}

private:
	static E raven_letter(char letter) { return E(static_cast<unsigned char>(letter)); }
	static size_t padding(ios_base &how, size_t count) { return how.width() <= 0 || size_t(how.width()) <= count ? 0 : how.width() - count; }
#ifdef _WIN64
	template <class N>
	static OI longer(OI to, ios_base &how, E fill, N value, char kind)
	{
		char format[8], wide[12], text[32];
		char *in = _Ifmt(format, kind, how.flags()), *out = wide;
		for (; *in; ++in)
			if (*in == 'l') {
				*out++ = 'I';
				*out++ = '6';
				*out++ = '4';
			} else
				*out++ = *in;
		*out = '\0';
		return _Iput(to, how, fill, text, _snprintf(text, sizeof text, wide, value));
	}
#endif
	static OI real(OI to, ios_base &how, E fill, double value, char size)
	{
		const bool fixed = (how.flags() & ios_base::floatfield) == ios_base::fixed;
		const int wanted = how.precision() <= 0 && !fixed ? 6 : int(how.precision());
		const int precision = wanted < MOST_DIGITS ? wanted : MOST_DIGITS;
		char format[8], text[400];
		const int count = _snprintf(text, sizeof text, _Ffmt(format, size, how.flags()), precision, value);
		/* More digits than a number has are zeros, before the exponent when there is one. */
		if (wanted <= precision || !memchr(text, localeconv()->decimal_point[0], count))
			return _Fput(to, how, fill, text, 0, count);
		string longer(text, count);
		size_t end = longer.find_first_of("eE");
		longer.insert(end == string::npos ? longer.size() : end, wanted - precision, '0');
		return _Fput(to, how, fill, longer.c_str(), 0, longer.size());
	}
};

}
