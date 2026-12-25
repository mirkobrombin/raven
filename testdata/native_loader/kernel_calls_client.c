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

static int lists(void)
{
	if (!EnumCalendarInfoW(hear, LOCALE_USER_DEFAULT, ENUM_ALL_CALENDARS, CAL_SMONTHNAME1) || heard != 1 || !same(first, L"January"))
		return 30;
	heard = 0;
	if (!EnumCalendarInfoExW(hear_calendar, LOCALE_USER_DEFAULT, CAL_GREGORIAN, CAL_SSHORTDATE) || heard < 2)
		return 31;
	heard = 0;
	/* The routine that answers FALSE hears no more. */
	if (!EnumTimeFormatsA(hear_narrow, LOCALE_USER_DEFAULT, 0) || heard != 1 || lstrcmpA(first_narrow, "h:mm:ss tt"))
		return 32;
	heard = 0;
	if (!EnumSystemLocalesA(hear_narrow, LCID_INSTALLED) || heard != 1 || lstrcmpA(first_narrow, "00000401"))
		return 33;
	heard = 0;
	return EnumDateFormatsW(hear, LOCALE_USER_DEFAULT, DATE_SHORTDATE) && heard > 1 ? 0 : 34;
}

static BOOL CALLBACK hear_language(HMODULE module, LPCWSTR type, LPCWSTR name, WORD found, LONG_PTR parameter)
{
	(void)module;
	if (type != (LPCWSTR)RT_RCDATA || name != MAKEINTRESOURCEW(101) || parameter != 77)
		return FALSE;
	language = found;
	++heard;
	return TRUE;
}

static BOOL CALLBACK stop_types(HMODULE module, LPWSTR type, LONG_PTR parameter)
{
	(void)module;
	(void)type;
	*(unsigned *)parameter += 1;
	return FALSE;
}

static int resources(void)
{
	unsigned types = 0;
	const HMODULE module = GetModuleHandleW(NULL);
	heard = 0;
	if (!EnumResourceLanguagesW(module, (LPCWSTR)RT_RCDATA, MAKEINTRESOURCEW(101), hear_language, 77) || heard != 2 || language != 0x40c)
		return 40;
	if (EnumResourceLanguagesW(module, (LPCWSTR)RT_RCDATA, L"#100", hear_language, 77) || GetLastError() != ERROR_RESOURCE_NAME_NOT_FOUND)
		return 41;
	if (EnumResourceTypesW(module, stop_types, (LONG_PTR)&types) || types != 1 || GetLastError() != ERROR_RESOURCE_ENUM_USER_STOP)
		return 42;
	return 0;
}

static volatile LONG ran;
static HANDLE done;

static VOID CALLBACK pool_callback(PTP_CALLBACK_INSTANCE instance, PVOID context)
{
	(void)instance;
	InterlockedExchange(&ran, *(LONG *)context);
	SetEvent(done);
}

static int files(void)
{
	WCHAR folder[MAX_PATH], from[MAX_PATH + 16], to[MAX_PATH + 16], text[32];
	DWORD type = 99, high = 99;
	LONG value = 5;
	if (!GetTempPathW(MAX_PATH, folder) || !GetTempFileNameW(folder, L"kc", 0, from))
		return 50;
	lstrcpyW(to, from);
	lstrcatW(to, L".two");
	if (CopyFile2(from, to, NULL) != S_OK || CopyFile2(from, to, &(COPYFILE2_EXTENDED_PARAMETERS){.dwSize = sizeof(COPYFILE2_EXTENDED_PARAMETERS),
			.dwCopyFlags = COPY_FILE_FAIL_IF_EXISTS}) != HRESULT_FROM_WIN32(ERROR_FILE_EXISTS))
		return 51;
	if (GetBinaryTypeW(from, &type) || GetLastError() != ERROR_BAD_EXE_FORMAT || GetCompressedFileSizeW(from, &high) || high)
		return 52;
	DeleteFileW(from);
	DeleteFileW(to);
	if (!GetModuleFileNameW(NULL, from, MAX_PATH) || !GetBinaryTypeW(from, &type) || type != (sizeof(void *) == 8 ? SCS_64BIT_BINARY : SCS_32BIT_BINARY))
		return 53;
	if (!WriteProfileStringW(L"raven test", L"key", L"value") || GetProfileStringW(L"raven test", L"key", L"", text, 32) != 5 || !same(text, L"value"))
		return 54;
	if (!WriteProfileStringW(L"raven test", NULL, NULL) || GetProfileIntW(L"raven test", L"key", 7) != 7)
		return 55;
	done = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (!TrySubmitThreadpoolCallback(pool_callback, &value, NULL) || WaitForSingleObject(done, 10000) || ran != 5)
		return 56;
	if (GetProcessIdOfThread(GetCurrentThread()) != GetCurrentProcessId())
		return 57;
	return NeedCurrentDirectoryForExePathW(L"dir\\name.exe") ? 0 : 58;
}

int raven_entry(void)
{
	int failed = heaps();
	if (!failed)
		failed = formats();
	if (!failed)
		failed = lists();
	if (!failed)
		failed = resources();
	return failed ? failed : files();
}
