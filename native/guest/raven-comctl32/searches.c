/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <windows.h>

/* The comparisons and searches of text that comctl32 exports by ordinal and shlwapi by name: the shell component is built with them too. */

/* ---- comparing ---- */

/* Stops at a terminator as the count alone would not, since the comparison functions take exact lengths. */
static int bounded_a(const char *text, int count)
{
	int length = 0;
	while (length < count && text[length])
		++length;
	return length;
}

static int bounded_w(const WCHAR *text, int count)
{
	int length = 0;
	while (length < count && text[length])
		++length;
	return length;
}

/* Narrow text is compared character by character, wide text word by word, where a hyphen hardly counts; nothing at all is less than wide
 * text, and the same as narrow text. */
static int compare_a(const char *left, const char *right, int count, DWORD flags)
{
	if (count <= 0 || !left || !right)
		return 0;
	return CompareStringA(GetThreadLocale(), flags | SORT_STRINGSORT, left, bounded_a(left, count), right, bounded_a(right, count)) - CSTR_EQUAL;
}

static int compare_w(const WCHAR *left, const WCHAR *right, int count, DWORD flags)
{
	if (!count)
		return 0;
	if (!left || !right)
		return -CSTR_EQUAL;
	if (count < 0)
		count = MAXLONG;
	return CompareStringW(GetThreadLocale(), flags, left, bounded_w(left, count), right, bounded_w(right, count)) - CSTR_EQUAL;
}

INT WINAPI StrCmpNA(LPCSTR left, LPCSTR right, INT count)
{
	return compare_a(left, right, count, 0);
}

INT WINAPI StrCmpNIA(LPCSTR left, LPCSTR right, INT count)
{
	return compare_a(left, right, count, NORM_IGNORECASE);
}

INT WINAPI StrCmpNW(LPCWSTR left, LPCWSTR right, INT count)
{
	return compare_w(left, right, count, 0);
}

INT WINAPI StrCmpNIW(LPCWSTR left, LPCWSTR right, INT count)
{
	return compare_w(left, right, count, NORM_IGNORECASE);
}

BOOL WINAPI IntlStrEqWorkerA(BOOL exact, LPCSTR left, LPCSTR right, INT count)
{
	return !compare_a(left, right, count < 0 ? MAXLONG : count, exact ? 0 : NORM_IGNORECASE);
}

BOOL WINAPI IntlStrEqWorkerW(BOOL exact, LPCWSTR left, LPCWSTR right, INT count)
{
	return !compare_w(left, right, count, exact ? 0 : NORM_IGNORECASE);
}

/* ---- finding characters ---- */

/* A character of narrow text as these functions take it: a double byte one as it lies in memory, its lead byte lowest. */
static WORD unit_a(const char *text)
{
	BYTE first = (BYTE)text[0];
	return IsDBCSLeadByte(first) && text[1] ? (WORD)(first | (BYTE)text[1] << 8) : first;
}
