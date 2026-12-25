/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The operators on texts and streams as plain functions, under which the first programs of Visual C++ 6 import them. */
#include "operators.h"

namespace std {

#define COMPARES(name, E, sign) \
	EXPORT bool __cdecl operator sign(const name &one, const name &two) { return operator sign<E, char_traits<E>, allocator<E>>(one, two); } \
	EXPORT bool __cdecl operator sign(const E *one, const name &two) { return operator sign<E, char_traits<E>, allocator<E>>(one, two); } \
	EXPORT bool __cdecl operator sign(const name &one, const E *two) { return operator sign<E, char_traits<E>, allocator<E>>(one, two); }
#define TEXTS(name, E) \
	COMPARES(name, E, ==) \
	COMPARES(name, E, !=) \
	COMPARES(name, E, <) \
	COMPARES(name, E, >) \
	COMPARES(name, E, <=) \
	COMPARES(name, E, >=) \
	EXPORT name __cdecl operator+(const name &one, const name &two) { return operator+<E, char_traits<E>, allocator<E>>(one, two); } \
	EXPORT name __cdecl operator+(const E *one, const name &two) { return operator+<E, char_traits<E>, allocator<E>>(one, two); } \
	EXPORT name __cdecl operator+(E one, const name &two) { return operator+<E, char_traits<E>, allocator<E>>(one, two); } \
	EXPORT name __cdecl operator+(const name &one, const E *two) { return operator+<E, char_traits<E>, allocator<E>>(one, two); } \
	EXPORT name __cdecl operator+(const name &one, E two) { return operator+<E, char_traits<E>, allocator<E>>(one, two); }
TEXTS(string, char)
TEXTS(wstring, wchar_t)

#define WRITES(E, type) \
	EXPORT basic_ostream<E> &__cdecl operator<<(basic_ostream<E> &to, type value) { return operator<<<E, char_traits<E>>(to, value); }
#define READS(E, type) \
	EXPORT basic_istream<E> &__cdecl operator>>(basic_istream<E> &from, type value) { return operator>><E, char_traits<E>>(from, value); }
WRITES(char, char)
WRITES(char, signed char)
WRITES(char, unsigned char)
WRITES(char, const char *)
WRITES(char, const signed char *)
WRITES(char, const unsigned char *)
WRITES(char, const string &)
WRITES(wchar_t, wchar_t)
WRITES(wchar_t, const wchar_t *)
WRITES(wchar_t, const short *)
WRITES(wchar_t, const wstring &)
READS(char, char &)
READS(char, signed char &)
READS(char, unsigned char &)
READS(char, char *)
READS(char, signed char *)
READS(char, unsigned char *)
READS(char, string &)
READS(wchar_t, wchar_t &)
READS(wchar_t, wchar_t *)
READS(wchar_t, short *)
READS(wchar_t, wstring &)

#define CHANGES(E) \
	EXPORT basic_ostream<E> &__cdecl endl(basic_ostream<E> &to) \
	{ \
		to.put(to.widen('\n')); \
		return to.flush(); \
	} \
	EXPORT basic_ostream<E> &__cdecl ends(basic_ostream<E> &to) { return to.put(E(0)); } \
	EXPORT basic_ostream<E> &__cdecl flush(basic_ostream<E> &to) { return to.flush(); } \
	EXPORT basic_istream<E> &__cdecl ws(basic_istream<E> &from) \
	{ \
		if (!from.eof()) \
			raven_reading<E, char_traits<E>>::spaces(from); \
		return from; \
	} \
	EXPORT basic_istream<E> &__cdecl getline(basic_istream<E> &from, basic_string<E> &text) \
	{ \
		return getline<E, char_traits<E>, allocator<E>>(from, text); \
	} \
	EXPORT basic_istream<E> &__cdecl getline(basic_istream<E> &from, basic_string<E> &text, E end) \
	{ \
		return getline<E, char_traits<E>, allocator<E>>(from, text, end); \
	}
CHANGES(char)
CHANGES(wchar_t)
