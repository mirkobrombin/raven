/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Characters and texts through streams, as templates. */
#pragma once
#include "streams.h"

namespace std {

inline char raven_plain(basic_ostream<char> &, char letter) { return letter; }
inline wchar_t raven_plain(basic_ostream<wchar_t> &, wchar_t letter) { return letter; }
inline wchar_t raven_wide(basic_ostream<wchar_t> &to, char letter) { return to.widen(letter); }

template <class E, class T>
EXPORT_BODY basic_ostream<E, T> &__cdecl operator<<(basic_ostream<E, T> &to, E letter)
{
	return raven_put<E, T, E>(to, &letter, 1, raven_plain);
}
template <class E, class T>
EXPORT_BODY basic_ostream<E, T> &__cdecl operator<<(basic_ostream<E, T> &to, const E *text)
{
	return raven_put<E, T, E>(to, text, T::length(text), raven_plain);
}
template <class E, class T, class A>
EXPORT_BODY basic_ostream<E, T> &__cdecl operator<<(basic_ostream<E, T> &to, const basic_string<E, T, A> &text)
{
	return raven_put<E, T, E>(to, text.c_str(), text.size(), raven_plain);
}
template <class E, class T>
EXPORT_BODY basic_istream<E, T> &__cdecl operator>>(basic_istream<E, T> &from, E &letter)
{
	return raven_reading<E, T>::letter(from, letter);
}
template <class E, class T>
EXPORT_BODY basic_istream<E, T> &__cdecl operator>>(basic_istream<E, T> &from, E *text)
{
	return raven_reading<E, T>::word(from, text);
}
template <class E, class T, class A>
EXPORT_BODY basic_istream<E, T> &__cdecl operator>>(basic_istream<E, T> &from, basic_string<E, T, A> &text)
{
	return raven_reading<E, T>::word(from, text);
}
template <class E, class T, class A>
EXPORT_BODY basic_istream<E, T> &__cdecl getline(basic_istream<E, T> &from, basic_string<E, T, A> &text, const E end)
{
	return raven_reading<E, T>::line(from, text, end);
}
template <class E, class T, class A>
EXPORT_BODY basic_istream<E, T> &__cdecl getline(basic_istream<E, T> &from, basic_string<E, T, A> &text)
{
	return raven_reading<E, T>::line(from, text, from.widen('\n'));
}

/* The signed and unsigned kinds of a character. */
#define OTHER_KIND(E, C) \
	template <class K, class T> \
	EXPORT_BODY basic_ostream<K, T> &__cdecl operator<<(basic_ostream<K, T> &to, const C *text) \
	{ \
		return operator<<<E, T>(to, reinterpret_cast<const E *>(text)); \
	} \
	template <class K, class T> \
	EXPORT_BODY basic_istream<K, T> &__cdecl operator>>(basic_istream<K, T> &from, C *text) \
	{ \
		return operator>><E, T>(from, reinterpret_cast<E *>(text)); \
	}
#define OTHER_LETTER(E, C) \
	template <class K, class T> \
	EXPORT_BODY basic_ostream<K, T> &__cdecl operator<<(basic_ostream<K, T> &to, C letter) \
	{ \
		return operator<<<E, T>(to, E(letter)); \
	} \
	template <class K, class T> \
	EXPORT_BODY basic_istream<K, T> &__cdecl operator>>(basic_istream<K, T> &from, C &letter) \
	{ \
		return operator>><E, T>(from, reinterpret_cast<E &>(letter)); \
	}
OTHER_KIND(char, signed char)
OTHER_KIND(char, unsigned char)
OTHER_KIND(wchar_t, short)
OTHER_LETTER(char, signed char)
OTHER_LETTER(char, unsigned char)
#undef OTHER_KIND
#undef OTHER_LETTER

}
