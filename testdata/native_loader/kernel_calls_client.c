/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Calls of kernel32 that stand on others: the walk over a heap, amounts of money, lists of the locale and of resources, copies and win.ini. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#include <windows.h>

static unsigned heard;
static WORD language;
static WCHAR first[64];
static char first_narrow[64];

static BOOL same(const WCHAR *left, const WCHAR *right)
{
	return CompareStringOrdinal(left, -1, right, -1, FALSE) == CSTR_EQUAL;
}

static int heaps(void)
{
	HANDLE handles[64], heap = HeapCreate(0, 0, 0);
	PROCESS_HEAP_ENTRY entry = {0};
	const DWORD count = GetProcessHeaps(64, handles);
	BOOL listed = FALSE, small = FALSE, large = FALSE;
	unsigned steps = 0;
	if (!heap || !count || count > 64)
		return 10;
	for (DWORD at = 0; at < count; ++at)
		listed |= handles[at] == GetProcessHeap();
	if (!listed)
		return 11;
	void *block = HeapAlloc(heap, 0, 100), *mapped = HeapAlloc(heap, 0, 0x200000);
	if (!block || !mapped || !HeapLock(heap))
		return 12;
	SetLastError(0);
	while (HeapWalk(heap, &entry) && ++steps < 10000) {
		small |= entry.lpData == block && entry.cbData == 100 && entry.wFlags & PROCESS_HEAP_ENTRY_BUSY;
		large |= entry.lpData == mapped && entry.cbData == 0x200000;
	}
	if (GetLastError() != ERROR_NO_MORE_ITEMS || !HeapUnlock(heap))
		return 13;
#ifdef _WIN64
	/* The thread that holds a heap goes on using it, as many times over as it asked for it. */
	if (!small || !large)
		return 14;
	if (!HeapLock(heap) || !HeapLock(heap) || !HeapFree(heap, 0, block) || !HeapUnlock(heap) || !HeapUnlock(heap))
		return 15;
	if (HeapUnlock(heap))
		return 16;
#endif
	return HeapDestroy(heap) ? 0 : 17;
}

static int formats(void)
{
	WCHAR text[64];
	char narrow[64];
	CURRENCYFMTW format = {1, 1, 3, (WCHAR *)L",", (WCHAR *)L".", 8, 3, (WCHAR *)L"EUR"};
	if (GetCurrencyFormatW(LOCALE_USER_DEFAULT, 0, L"1234567.891", NULL, text, 64) != 14 || !same(text, L"$1,234,567.89"))
		return 20;
	if (!GetCurrencyFormatW(LOCALE_USER_DEFAULT, 0, L"-0.5", NULL, text, 64) || !same(text, L"($0.50)"))
		return 21;
	if (!GetCurrencyFormatEx(L"en-US", 0, L"-1234.56", &format, text, 64) || !same(text, L"-1.234,6 EUR"))
		return 22;
	if (GetCurrencyFormatW(LOCALE_USER_DEFAULT, 0, L"1x", NULL, text, 64) || GetLastError() != ERROR_INVALID_PARAMETER)
		return 23;
	if (GetNumberFormatA(LOCALE_USER_DEFAULT, 0, "-1234.5", NULL, narrow, 64) != 10 || lstrcmpA(narrow, "-1,234.50"))
		return 24;
	if (GetNumberFormatA(LOCALE_USER_DEFAULT, 0, "1234.5", NULL, narrow, 3) || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
		return 25;
	return 0;
}

static BOOL CALLBACK hear(LPWSTR text)
{
	if (!heard++)
		lstrcpynW(first, text, 64);
	return TRUE;
}

static BOOL CALLBACK hear_narrow(LPSTR text)
{
	if (!heard++)
		lstrcpynA(first_narrow, text, 64);
	return FALSE;
}

static BOOL CALLBACK hear_calendar(LPWSTR text, CALID calendar)
{
	heard += calendar == CAL_GREGORIAN && text[0];
	return TRUE;
}
