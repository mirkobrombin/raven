/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Characters: their classes, their codes in the code page of a locale, their capitals and their order. */
#include "numbers.h"

enum { LC_COLLATE = 1, LC_CTYPE = 2, EILSEQ = 42, MB_ERR_INVALID_CHARS = 8, CT_CTYPE1 = 1, LCMAP_LOWERCASE = 0x100, LCMAP_UPPERCASE = 0x200,
	LCMAP_SORTKEY = 0x400 };

extern "C" const unsigned short *__cdecl __pctype_func();

extern "C" {

_Collvec __cdecl _Getcoll() { return { ___lc_handle_func()[LC_COLLATE], ___lc_codepage_func() }; }

_Ctypevec __cdecl _Getctype()
{
	_Ctypevec made = { ___lc_handle_func()[LC_CTYPE], ___lc_codepage_func(), reinterpret_cast<const short *>(__pctype_func()), 0 };
	void *const copy = malloc(256 * sizeof(short));
	if (copy) {
		made.table = static_cast<const short *>(memcpy(copy, made.table, 256 * sizeof(short)));
		made.owned = 1;
	}
	return made;
}

_Cvtvec __cdecl _Getcvt() { return { ___lc_handle_func()[LC_CTYPE], ___lc_codepage_func() }; }

/* The state is the first byte of a character whose second is yet to come. */
int __cdecl _Mbrtowc(wchar_t *to, const char *from, size_t count, mbstate_t *state, const _Cvtvec *how)
{
	static mbstate_t own;
	if (!from || !count)
		return 0;
	if (!state)
		state = &own;
	wchar_t wide = 0;
	if (!*from && !*state) {
		if (to)
			*to = 0;
		return 0;
	}
	if (!how->hand) {
		if (to)
			*to = static_cast<unsigned char>(*from);
		return 1;
	}
	char pair[2];
	int length = 1;
	if (*state) {
		pair[0] = char(*state);
		pair[1] = *from;
		length = 2;
		*state = 0;
	} else {
		pair[0] = *from;
		if (IsDBCSLeadByteEx(how->page, static_cast<unsigned char>(*from))) {
			if (count < 2) {
				*state = static_cast<unsigned char>(*from);
				return -2;
			}
			pair[1] = from[1];
			length = 2;
			++from;
		}
	}
	if (!MultiByteToWideChar(how->page, MB_ERR_INVALID_CHARS, pair, length, &wide, 1)) {
		*_errno() = EILSEQ;
		return -1;
	}
	if (to)
		*to = wide;
	return length == 2 && from[0] == pair[1] && count < 2 ? 1 : length;
}

int __cdecl __Wcrtomb_lk(char *to, wchar_t letter, mbstate_t *, const _Cvtvec *how)
{
	if (!how->hand) {
		if (letter < 256) {
			*to = char(letter);
			return 1;
		}
	} else {
		int replaced = 0;
		const int count = WideCharToMultiByte(how->page, 0, &letter, 1, to, 5, nullptr, &replaced);
		if (count && !replaced)
			return count;
	}
	*_errno() = EILSEQ;
	return -1;
}

int __cdecl _Wcrtomb(char *to, wchar_t letter, mbstate_t *state, const _Cvtvec *how) { return to ? __Wcrtomb_lk(to, letter, state, how) : 0; }

static int cased(int letter, const _Ctypevec *how, bool upper)
{
	if (!how->hand)
		return letter >= (upper ? 'a' : 'A') && letter <= (upper ? 'z' : 'Z') ? letter ^ 0x20 : letter;
	if (letter < 0 || letter > 255)
		return letter;
	const char byte = char(letter);
	char back[4];
	wchar_t wide;
	if (!MultiByteToWideChar(how->page, MB_ERR_INVALID_CHARS, &byte, 1, &wide, 1))
		return letter;
	wide = raven_wide_case(wide, how, upper);
	return WideCharToMultiByte(how->page, 0, &wide, 1, back, sizeof back, nullptr, nullptr) == 1 ? static_cast<unsigned char>(back[0]) : letter;
}

int __cdecl _Tolower(int letter, const _Ctypevec *how) { return cased(letter, how, false); }
int __cdecl _Toupper(int letter, const _Ctypevec *how) { return cased(letter, how, true); }

/* The text in wide characters, for operator delete. */
static wchar_t *widened(const char *first, const char *last, unsigned int page, int &count)
{
	wchar_t *const made = static_cast<wchar_t *>(operator new((last - first + 1) * sizeof(wchar_t)));
	count = first == last ? 0 : MultiByteToWideChar(page, 0, first, int(last - first), made, int(last - first));
	return made;
}

int __cdecl _Strcoll(const char *first, const char *last, const char *other, const char *other_last, const _Collvec *how)
{
	const size_t length = last - first, other_length = other_last - other;
	if (!how->hand) {
		const int order = memcmp(first, other, length < other_length ? length : other_length);
		return order ? order : length == other_length ? 0 : length < other_length ? -1 : 1;
	}
	int count, other_count;
	wchar_t *const one = widened(first, last, how->page, count), *const two = widened(other, other_last, how->page, other_count);
	const int order = CompareStringW(how->hand, 0, one, count, two, other_count) - 2;
	operator delete(one);
	operator delete(two);
	return order;
}

size_t __cdecl _Strxfrm(char *to, char *to_last, const char *first, const char *last, const _Collvec *how)
{
	const size_t length = last - first, room = to_last - to;
	if (!how->hand || !length) {
		if (length <= room)
			memcpy(to, first, length);
		return length;
	}
	int count;
	wchar_t *const wide = widened(first, last, how->page, count);
	const int needed = LCMapStringW(how->hand, LCMAP_SORTKEY, wide, count, nullptr, 0);
	if (size_t(needed) <= room)
		LCMapStringW(how->hand, LCMAP_SORTKEY, wide, count, reinterpret_cast<wchar_t *>(to), int(room));
	operator delete(wide);
	return needed;
}

/* The classes and mappings that C has no name for in this library's time. */
EXPORT unsigned short __cdecl wctype(const char *name)
{
	static const struct {
		const char *name;
		unsigned short mask;
	} classes[] = { { "alnum", 0x107 }, { "alpha", 0x103 }, { "cntrl", 0x20 }, { "digit", 4 }, { "graph", 0x117 }, { "lower", 2 },
		{ "print", 0x157 }, { "punct", 0x10 }, { "space", 8 }, { "upper", 1 }, { "xdigit", 0x80 } };
	for (const auto &one : classes)
		if (!strcmp(one.name, name))
			return one.mask;
	return 0;
}

EXPORT wchar_t __cdecl wctrans(const char *name) { return !strcmp(name, "tolower") ? 2 : !strcmp(name, "toupper") ? 1 : 0; }

EXPORT wchar_t __cdecl towctrans(wchar_t letter, wchar_t way)
{
	const _Ctypevec how = { ___lc_handle_func()[LC_CTYPE], ___lc_codepage_func(), nullptr, 0 };
	return raven_wide_case(letter, &how, way == 1);
}

}

short raven_wide_class(wchar_t letter)
{
	unsigned short classes = 0;
	GetStringTypeW(CT_CTYPE1, &letter, 1, &classes);
	return short(classes);
}

wchar_t raven_wide_case(wchar_t letter, const _Ctypevec *how, bool upper)
{
	if (!how->hand || letter == 0xffff)
		return letter >= (upper ? 'a' : 'A') && letter <= (upper ? 'z' : 'Z') ? letter ^ 0x20 : letter;
	wchar_t made;
	return LCMapStringW(how->hand, upper ? LCMAP_UPPERCASE : LCMAP_LOWERCASE, &letter, 1, &made, 1) ? made : letter;
}
