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

LPSTR WINAPI StrDupA(LPCSTR text)
{
	const int size = text ? lstrlenA(text) + 1 : 0;
	char *const copy = text ? LocalAlloc(LMEM_FIXED, size) : NULL;
	if (copy)
		memcpy(copy, text, size);
	return copy;
}

int WINAPI SHUnicodeToAnsiCP(UINT page, LPCWSTR from, LPSTR to, int room)
{
	if (!to || room <= 0)
		return 0;
	*to = 0;
	if (!from)
		return 1;
	int length = lstrlenW(from), written;
	while (!(written = WideCharToMultiByte(page, 0, from, length + 1, to, room, NULL, NULL)) && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
		/* As many whole characters as fit before the null. */
		int count = 0, size = 0;
		while (count < length) {
			const int more = WideCharToMultiByte(page, 0, from + count, 1, NULL, 0, NULL, NULL);
			if (size + more >= room)
				break;
			size += more;
			++count;
		}
		WideCharToMultiByte(page, 0, from, count, to, size, NULL, NULL);
		to[size] = 0;
		return size + 1;
	}
	return written;
}

int WINAPI SHAnsiToUnicodeCP(UINT page, LPCSTR from, LPWSTR to, int room)
{
	if (!to || room <= 0)
		return 0;
	*to = 0;
	if (!from)
		return 1;
	int written = MultiByteToWideChar(page, 0, from, -1, to, room);
	if (!written && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
		to[room - 1] = 0;
		written = room;
	}
	return written;
}

int WINAPI SHUnicodeToAnsi(LPCWSTR from, LPSTR to, int room) { return SHUnicodeToAnsiCP(CP_ACP, from, to, room); }
int WINAPI SHAnsiToUnicode(LPCSTR from, LPWSTR to, int room) { return SHAnsiToUnicodeCP(CP_ACP, from, to, room); }

int WINAPI SHAnsiToAnsi(LPCSTR from, LPSTR to, int room)
{
	int at = 0;
	if (!to || room <= 0 || !from)
		return 0;
	for (; at + 1 < room && from[at]; ++at)
		to[at] = from[at];
	to[at] = 0;
	return from[at] ? 0 : at + 1;
}

int WINAPI SHUnicodeToUnicode(LPCWSTR from, LPWSTR to, int room)
{
	int at = 0;
	if (!to || room <= 0 || !from)
		return 0;
	for (; at + 1 < room && from[at]; ++at)
		to[at] = from[at];
	to[at] = 0;
	return from[at] ? 0 : at + 1;
}

/* ---- searches ---- */

LPCWSTR WINAPI StrChrNW(LPCWSTR text, WCHAR wanted, UINT count)
{
	for (; text && count && *text; --count, ++text)
		if (*text == wanted)
			return text;
	return NULL;
}

LPSTR WINAPI StrChrIA(LPCSTR text, WORD wanted)
{
	for (; text && *text; text = CharNextA(text)) {
		const WORD letter = IsDBCSLeadByte(*text) && text[1] ? (BYTE)text[0] | (BYTE)text[1] << 8 : (BYTE)*text;
		if (!ChrCmpIA(letter, wanted))
			return (LPSTR)text;
	}
	return NULL;
}
