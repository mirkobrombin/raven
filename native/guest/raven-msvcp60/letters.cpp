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
