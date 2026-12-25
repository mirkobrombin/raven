/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: shlwapi's comparisons, copies and searches of text, sizes and spans of time as people read them, and hashes. */
#include "items.h"
#include <wininet.h>

static WCHAR small(WCHAR letter) { return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter; }

/* ---- one character ---- */

BOOL WINAPI IsCharSpaceW(WCHAR letter)
{
	WORD type = 0;
	return GetStringTypeW(CT_CTYPE1, &letter, 1, &type) && (type & C1_SPACE);
}

BOOL WINAPI IsCharSpaceA(CHAR letter)
{
	WCHAR wide = 0;
	return MultiByteToWideChar(CP_ACP, 0, &letter, 1, &wide, 1) && IsCharSpaceW(wide);
}

/* FALSE for two characters that are the same but for their case. A lead byte is the low one of its pair. */
BOOL WINAPI ChrCmpIA(WORD first, WORD second)
{
	const char a[] = {(char)first, first > 0xff ? (char)(first >> 8) : 0, 0}, b[] = {(char)second, second > 0xff ? (char)(second >> 8) : 0, 0};
	return CompareStringA(GetThreadLocale(), NORM_IGNORECASE, a, -1, b, -1) != CSTR_EQUAL;
}

/* ---- comparisons by code, whatever the language ---- */

static int differ(const void *a, const void *b, int count, BOOL wide, BOOL either_case)
{
	for (int at = 0; at < count; ++at) {
		WCHAR one = wide ? ((const WCHAR *)a)[at] : ((const BYTE *)a)[at], other = wide ? ((const WCHAR *)b)[at] : ((const BYTE *)b)[at];
		if (either_case)
			one = small(one), other = small(other);
		if (one != other || !one)
			return (int)one - (int)other;
	}
	return 0;
}

int WINAPI StrCmpCA(LPCSTR a, LPCSTR b) { return differ(a, b, MAXLONG, FALSE, FALSE); }
int WINAPI StrCmpCW(LPCWSTR a, LPCWSTR b) { return differ(a, b, MAXLONG, TRUE, FALSE); }
int WINAPI StrCmpICA(LPCSTR a, LPCSTR b) { return differ(a, b, MAXLONG, FALSE, TRUE); }
int WINAPI StrCmpICW(LPCWSTR a, LPCWSTR b) { return differ(a, b, MAXLONG, TRUE, TRUE); }
int WINAPI StrCmpNCA(LPCSTR a, LPCSTR b, int count) { return differ(a, b, count, FALSE, FALSE); }
int WINAPI StrCmpNCW(LPCWSTR a, LPCWSTR b, int count) { return differ(a, b, count, TRUE, FALSE); }

/* ---- copies ---- */

LPWSTR WINAPI StrCpyW(LPWSTR to, LPCWSTR from)
{
	if (to && from)
		lstrcpyW(to, from);
	return to;
}

LPWSTR WINAPI StrCatW(LPWSTR to, LPCWSTR from)
{
	if (to && from)
		lstrcatW(to, from);
	return to;
}

DWORD WINAPI StrCatChainW(LPWSTR to, DWORD room, DWORD at, LPCWSTR from)
{
	if (at == (DWORD)-1)
		at = lstrlenW(to);
	if (at >= room)
		return at;
	for (; at + 1 < room && *from; ++at)
		to[at] = *from++;
	to[at] = 0;
	return at;
}

LPSTR WINAPI StrCatBuffA(LPSTR to, LPCSTR from, int room)
{
	const int length = to ? lstrlenA(to) : 0;
	if (to && from && length < room)
		lstrcpynA(to + length, from, room - length);
	return to;
}

LPSTR WINAPI StrNCatA(LPSTR to, LPCSTR from, int room)
{
	if (to && from && room > 0)
		lstrcpynA(to + lstrlenA(to), from, room);
	return to;
}
