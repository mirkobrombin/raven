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

static LPCWSTR within(LPCWSTR text, LPCWSTR wanted, UINT count, BOOL either_case)
{
	const UINT length = wanted ? lstrlenW(wanted) : 0;
	if (!text || !length)
		return NULL;
	for (; count >= length && *text; --count, ++text)
		if (CompareStringOrdinal(text, min((int)length, lstrlenW(text)), wanted, length, either_case) == CSTR_EQUAL)
			return text;
	return NULL;
}

LPCWSTR WINAPI StrStrNW(LPCWSTR text, LPCWSTR wanted, UINT count) { return within(text, wanted, count, FALSE); }
LPCWSTR WINAPI StrStrNIW(LPCWSTR text, LPCWSTR wanted, UINT count) { return within(text, wanted, count, TRUE); }

/* ---- menus ---- */

/* Takes the marks out of the text of a menu item and gives the letter the first one marked. */
WCHAR WINAPI SHStripMneumonicW(LPWSTR text)
{
	WCHAR marked = 0, *to = text;
	for (const WCHAR *from = text; *from; ++from) {
		if (*from == '&' && from[1]) {
			if (from[1] != '&' && !marked)
				marked = from[1];
			++from;
		}
		*to++ = *from;
	}
	*to = 0;
	return marked ? marked : *text;
}

CHAR WINAPI SHStripMneumonicA(LPSTR text)
{
	char marked = 0, *to = text;
	for (const char *from = text; *from; ++from) {
		if (*from == '&' && from[1]) {
			if (from[1] != '&' && !marked)
				marked = from[1];
			++from;
		}
		if (IsDBCSLeadByte(*from) && from[1])
			*to++ = *from++;
		*to++ = *from;
	}
	*to = 0;
	return marked ? marked : *text;
}

/* ---- sizes and spans of time ---- */

/* A size in thousandths of a unit, 0 for a kilobyte; the bits below a millionth of the unit are left out. */
static ULONGLONG thousandths(ULONGLONG size, int unit)
{
	const int bits = 10 * unit + 10, kept = min(bits, 20);
	return (size >> bits) * 1000 + ((size >> (bits - kept) & ((1u << kept) - 1)) * 1000 >> kept);
}

/* Three digits of the largest unit the size reaches, the others cut off or rounded. */
static HRESULT size_text(ULONGLONG size, BOOL round, WCHAR *out, UINT room)
{
	static const WCHAR *const units[] = {L"KB", L"MB", L"GB", L"TB", L"PB", L"EB"};
	WCHAR text[32], point[4] = L".";
	if (size < 1024) {
		wsprintfW(text, L"%d bytes", (int)size);
	} else {
		int unit = 0;
		while (unit < 5 && size >> (10 * unit + 10) >= 1024)
			++unit;
		ULONGLONG parts = thousandths(size, unit);
		if (round) {
			parts += parts >= 100000 ? 500 : parts >= 10000 ? 50 : 5;
			if (parts >= 1024000 && unit < 5)
				parts = 1000, ++unit;
		} else if (parts >= 1000000 && unit < 5) {
			/* From a thousand on, the next unit has the three digits. */
			parts = thousandths(size, ++unit);
		}
		const int number = (int)(parts / 1000), rest = (int)(parts % 1000);
		GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, point, ARRAYSIZE(point));
		if (number >= 100)
			wsprintfW(text, L"%d %s", number, units[unit]);
		else if (number >= 10)
			wsprintfW(text, L"%d%s%d %s", number, point, rest / 100, units[unit]);
		else
			wsprintfW(text, L"%d%s%02d %s", number, point, rest / 10, units[unit]);
	}
	if ((UINT)lstrlenW(text) >= room)
		return E_FAIL;
	lstrcpyW(out, text);
	return S_OK;
}

HRESULT WINAPI StrFormatByteSizeEx(ULONGLONG size, SFBS_FLAGS flags, PWSTR out, UINT room)
{
	if (!out || !room || (flags != SFBS_FLAGS_ROUND_TO_NEAREST_DISPLAYED_DIGIT && flags != SFBS_FLAGS_TRUNCATE_UNDISPLAYED_DECIMAL_DIGITS))
		return E_INVALIDARG;
	return size_text(size, flags == SFBS_FLAGS_ROUND_TO_NEAREST_DISPLAYED_DIGIT, out, room);
}

LPSTR WINAPI StrFormatByteSize64A(LONGLONG size, LPSTR out, UINT room)
{
	WCHAR text[32];
	if (!out || !room)
		return out;
	if (size < 0)
		wsprintfW(text, L"%d bytes", (int)size);
	else
		size_text(size, FALSE, text, ARRAYSIZE(text));
	SHUnicodeToAnsi(text, out, room);
	return out;
}

LPSTR WINAPI StrFormatByteSizeA(DWORD size, LPSTR out, UINT room) { return StrFormatByteSize64A(size, out, room); }

/* Hours, minutes and seconds with as many digits as the caller wants; those past them are zeros. */
int WINAPI StrFromTimeIntervalW(LPWSTR out, UINT room, DWORD milliseconds, int digits)
{
	const DWORD seconds = milliseconds / 1000 + (milliseconds % 1000 >= 500);
	const struct { DWORD count; const WCHAR *unit; } parts[] = {{seconds / 3600, L" hr"}, {seconds / 60 % 60, L" min"}, {seconds % 60, L" sec"}};
	WCHAR text[64] = L"";
	for (int part = 0; part < 3 && (digits > 0 || !*text); ++part) {
		WCHAR number[16];
		if (!parts[part].count && part < 2)
			continue;
		const int length = wsprintfW(number, L"%u", parts[part].count);
		for (int at = max(digits, 0); at < length; ++at)
			number[at] = '0';
		digits -= length;
		lstrcatW(text, L" ");
		lstrcatW(text, number);
		lstrcatW(text, parts[part].unit);
	}
	if (!out || !room)
		return lstrlenW(text);
	lstrcpynW(out, text, room);
	return lstrlenW(out);
}

int WINAPI StrFromTimeIntervalA(LPSTR out, UINT room, DWORD milliseconds, int digits)
{
	WCHAR text[64];
	const int length = StrFromTimeIntervalW(text, ARRAYSIZE(text), milliseconds, digits);
	return out && room ? SHUnicodeToAnsi(text, out, room) - 1 : length;
}

/* A time as the user's settings show it. */
int WINAPI SHFormatDateTimeW(const FILETIME *time, DWORD *flags, LPWSTR out, UINT room)
{
	const DWORD wanted = flags ? *flags : FDTF_DEFAULT;
	FILETIME local;
	SYSTEMTIME fields;
	int length = 0;
	if (!time || !out || !room || !FileTimeToLocalFileTime(time, &local) || !FileTimeToSystemTime(&local, &fields))
		return 0;
	*out = 0;
	if (wanted & (FDTF_SHORTDATE | FDTF_LONGDATE)) {
		DWORD form = wanted & FDTF_LONGDATE ? DATE_LONGDATE : DATE_SHORTDATE;
		if (wanted & FDTF_LTRDATE)
			form |= DATE_LTRREADING;
		if (wanted & FDTF_RTLDATE)
			form |= DATE_RTLREADING;
		length = GetDateFormatW(LOCALE_USER_DEFAULT, form, &fields, NULL, out, room);
		if (length && wanted & (FDTF_SHORTTIME | FDTF_LONGTIME)) {
			const WCHAR *const between = wanted & FDTF_LONGDATE ? L", " : L" ";
			if (length + lstrlenW(between) < (int)room) {
				lstrcpyW(out + length - 1, between);
				length += lstrlenW(between);
			}
		}
	}
	if (wanted & (FDTF_SHORTTIME | FDTF_LONGTIME)) {
		const int at = length ? length - 1 : 0;
		const int more = GetTimeFormatW(LOCALE_USER_DEFAULT, wanted & FDTF_LONGTIME ? 0 : TIME_NOSECONDS, &fields, NULL, out + at, room - at);
		length = more ? at + more : 0;
	}
	return length;
}

int WINAPI SHFormatDateTimeA(const FILETIME *time, DWORD *flags, LPSTR out, UINT room)
{
	WCHAR text[256];
	if (!out || !room || !SHFormatDateTimeW(time, flags, text, ARRAYSIZE(text)))
		return 0;
	return SHUnicodeToAnsi(text, out, room);
}

/* ---- names the shell gives ---- */

HRESULT WINAPI StrRetToBSTR(STRRET *given, LPCITEMIDLIST list, BSTR *out)
{
	WCHAR *text;
	const HRESULT status = StrRetToStrW(given, list, &text);
	*out = NULL;
	if (FAILED(status))
		return status;
	*out = SysAllocString(text);
	CoTaskMemFree(text);
	return *out ? S_OK : E_OUTOFMEMORY;
}

HRESULT WINAPI StrRetToStrA(STRRET *given, LPCITEMIDLIST list, LPSTR *out)
{
	WCHAR *text;
	const HRESULT status = StrRetToStrW(given, list, &text);
	*out = NULL;
	if (FAILED(status))
		return status;
	const int size = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	if ((*out = CoTaskMemAlloc(size)))
		WideCharToMultiByte(CP_ACP, 0, text, -1, *out, size, NULL, NULL);
	CoTaskMemFree(text);
	return *out ? S_OK : E_OUTOFMEMORY;
}

/* ---- hashes ---- */

/* Pearson's permutation of the bytes (Communications of the ACM 33, 1990), read down its columns. */
static const BYTE permutation[] = {
	1, 14, 110, 25, 97, 174, 132, 119, 138, 170, 125, 118, 27, 233, 140, 51, 87, 197, 177, 107, 234, 169, 56, 68, 30, 7, 173, 73, 188, 40, 36, 65,
	49, 213, 104, 190, 57, 211, 148, 223, 48, 115, 15, 2, 67, 186, 210, 28, 12, 181, 103, 70, 22, 58, 75, 78, 183, 167, 238, 157, 124, 147, 172, 144,
	176, 161, 141, 86, 60, 66, 128, 83, 156, 241, 79, 46, 168, 198, 41, 254, 178, 85, 253, 237, 250, 154, 133, 88, 35, 206, 95, 116, 252, 192, 54, 221,
	102, 218, 255, 240, 82, 106, 158, 201, 61, 3, 89, 9, 42, 155, 159, 93, 166, 80, 50, 34, 175, 195, 100, 99, 26, 150, 16, 145, 4, 33, 8, 189,
	121, 64, 77, 72, 208, 245, 130, 122, 143, 55, 105, 134, 29, 164, 185, 194, 193, 239, 101, 242, 5, 171, 126, 11, 74, 59, 137, 228, 108, 191, 232, 139,
	6, 24, 81, 20, 127, 17, 91, 92, 251, 151, 225, 207, 21, 98, 113, 112, 84, 226, 18, 214, 199, 187, 13, 32, 94, 220, 224, 212, 247, 204, 196, 43,
	249, 236, 45, 244, 111, 182, 153, 136, 129, 90, 217, 202, 19, 165, 231, 71, 230, 142, 96, 227, 62, 179, 246, 114, 162, 53, 160, 215, 205, 180, 47, 109,
	44, 38, 31, 149, 135, 0, 216, 52, 63, 23, 37, 69, 39, 117, 146, 184, 163, 200, 222, 235, 248, 243, 219, 10, 152, 131, 123, 229, 203, 76, 120, 209,
};

HRESULT WINAPI HashData(LPBYTE data, DWORD size, LPBYTE hash, DWORD room)
{
	if (IsBadReadPtr(data, size) || IsBadWritePtr(hash, room))
		return E_INVALIDARG;
	for (DWORD at = 0; at < room; ++at)
		hash[at] = (BYTE)at;
	while (size--)
		for (DWORD at = 0; at < room; ++at)
			hash[at] = permutation[hash[at] ^ data[size]];
	return S_OK;
}

HRESULT WINAPI UrlHashA(LPCSTR url, LPBYTE hash, DWORD room)
{
	return IsBadStringPtrA(url, -1) || IsBadWritePtr(hash, room) ? E_INVALIDARG : HashData((LPBYTE)url, lstrlenA(url), hash, room);
}

HRESULT WINAPI UrlHashW(LPCWSTR url, LPBYTE hash, DWORD room)
{
	char text[INTERNET_MAX_URL_LENGTH];
	if (IsBadStringPtrW(url, -1) || IsBadWritePtr(hash, room))
		return E_INVALIDARG;
	SHUnicodeToAnsi(url, text, sizeof text);
	return UrlHashA(text, hash, room);
}
