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
