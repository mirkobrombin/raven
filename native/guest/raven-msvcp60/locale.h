/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Locales of the C++ library of Visual C++ 6, and the parts of them that know characters: their classes, codes and order. */
#pragma once
#include "string.h"

/* The language and code page a part was made for; the table of character classes is the C library's, or a copy to be freed. */
struct _Collvec {
	unsigned long hand;
	unsigned int page;
};
struct _Ctypevec {
	unsigned long hand;
	unsigned int page;
	const short *table;
	int owned;
};
struct _Cvtvec {
	unsigned long hand;
	unsigned int page;
};

extern "C" {
EXPORT _Collvec __cdecl _Getcoll();
EXPORT _Ctypevec __cdecl _Getctype();
EXPORT _Cvtvec __cdecl _Getcvt();
EXPORT int __cdecl _Mbrtowc(wchar_t *, const char *, size_t, mbstate_t *, const _Cvtvec *);
EXPORT int __cdecl _Wcrtomb(char *, wchar_t, mbstate_t *, const _Cvtvec *);
EXPORT int __cdecl __Wcrtomb_lk(char *, wchar_t, mbstate_t *, const _Cvtvec *);
EXPORT int __cdecl _Strcoll(const char *, const char *, const char *, const char *, const _Collvec *);
EXPORT size_t __cdecl _Strxfrm(char *, char *, const char *, const char *, const _Collvec *);
EXPORT int __cdecl _Tolower(int, const _Ctypevec *);
EXPORT int __cdecl _Toupper(int, const _Ctypevec *);
}

/* The wide forms, which Windows keeps inside the library. */
short raven_wide_class(wchar_t letter);
wchar_t raven_wide_case(wchar_t letter, const _Ctypevec *how, bool upper);
int raven_wide_order(const wchar_t *first, const wchar_t *last, const wchar_t *other, const wchar_t *other_last);
size_t raven_wide_key(wchar_t *to, wchar_t *to_last, const wchar_t *first, const wchar_t *last);

namespace std {

class EXPORT _Timevec {
public:
	_Timevec(void *names = nullptr) : names_(names) {}
	_Timevec(const _Timevec &other) : names_(nullptr) { *this = other; }
	~_Timevec() { free(names_); }
	/* The names go to the copy, as only one may free them. */
	_Timevec &operator=(const _Timevec &other)
	{
		free(names_);
		names_ = other.names_;
		const_cast<_Timevec &>(other).names_ = nullptr;
		return *this;
	}
	void *_Getptr() const { return names_; }

private:
	void *names_;
};

/* While one of these lives the C library works in the locale named. */
class EXPORT _Locinfo {
public:
	_Locinfo(const char *name = "C");
	_Locinfo(int categories, const char *name);
	~_Locinfo();
	_Locinfo &_Addcats(int categories, const char *name);
	string _Getname() const { return now_; }
	_Collvec _Getcoll() const { return ::_Getcoll(); }
	_Ctypevec _Getctype() const { return ::_Getctype(); }
	_Cvtvec _Getcvt() const { return ::_Getcvt(); }
	const lconv *_Getlconv() const { return localeconv(); }
	_Timevec _Gettnames() const { return _Timevec(::_Gettnames()); }
	const char *_Getdays() const;
	const char *_Getmonths() const;
	const char *_Getfalse() const { return "false"; }
	const char *_Gettrue() const { return "true"; }
	const char *_Getno() const { return "no"; }
	const char *_Getyes() const { return "yes"; }

private:
	string days_, months_, before_, now_;
	_Lockit lock_;
};
