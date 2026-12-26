/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Small calls about text that programs make with odd arguments: the sizes wsprintf knows, the character before another, the parts of a combo box,
 * strings a module lacks, and calls whose memory isn't there. */
#include <windows.h>
#include <shlwapi.h>
#ifndef SHOW_LINES
#include "user_text_answers.inc"
#endif
#include "measured_lines.h"

static int asked;
static WNDPROC combo_before;

static LRESULT CALLBACK combo_procedure(HWND window, UINT message, WPARAM wide, LPARAM narrow)
{
	if (message == CB_GETCOMBOBOXINFO)
		++asked;
	return CallWindowProcW(combo_before, window, message, wide, narrow);
}

static void show_format(const char *format, ...)
{
	char narrow[1025];
	WCHAR wide[1025], wide_format[64];
	va_list values;
	va_start(values, format);
	const int size = wvsprintfA(narrow, format, values);
	va_end(values);
	MultiByteToWideChar(CP_ACP, 0, format, -1, wide_format, ARRAYSIZE(wide_format));
	va_start(values, format);
	const int wide_size = wvsprintfW(wide, wide_format, values);
	va_end(values);
	note("%d [%s] %d [%ls]\n", size, narrow, wide_size, wide);
}

static void show_before(UINT page, const char *text, int at)
{
	const char *const found = CharPrevExA((WORD)page, text, text + at, 0);
	note("before %d in %u: %d\n", at, page, found ? (int)(found - text) : -99);
}

void raven_entry(void)
{
	char text[64];
	WCHAR wide[64];
	const INT64 large = 0x123456789abcdef0ll;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	show_format("%I64x %d", large, 7);
	show_format("%I64d %I64u %I32x", -large, large, 0xfedcba98u);
	show_format("%016I64X|%-20I64d|", large, large);
	show_format("%Id %Ix", (INT_PTR)-5, (INT_PTR)0x1234);
	show_format("%lld %llu", -large, large);
	show_format("%hd %hu %ld", 70000, 70000, 70000);
	show_format("%hx %hX %hi", 0x12345, 0x12345, 0x12345);
	show_format("100%% %q tail %d", 1, 2);
	show_format("%-6q|%06e|%lq|%d", 1, 2, 3, 4);
	show_format("%lls|%hhd|%lhd|%d%", 1, 2, 3, 4);
	show_format("%wd|%ws|%d", 1, L"wide", 4);
	{
		char short_text[64];
		note("shell %d", wnsprintfA(short_text, sizeof short_text, "%q %hu %d|", 70000, 70001));
		note(" [%s]\n", short_text);
	}
	/* A Japanese text: one byte, two characters of two bytes each, and one byte. */
	static const char japanese[] = "a\x82\xa0\x82\xa2z";
	for (int at = 0; at <= 6; ++at)
		show_before(932, japanese, at);
	for (int at = 0; at <= 2; ++at)
		show_before(1252, japanese, at);
	const HWND combo = CreateWindowExW(0, L"ComboBox", NULL, WS_POPUP | CBS_DROPDOWN, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
	combo_before = (WNDPROC)SetWindowLongPtrW(combo, GWLP_WNDPROC, (LONG_PTR)combo_procedure);
	COMBOBOXINFO info = {sizeof info};
	BOOL good = GetComboBoxInfo(combo, &info);
	note("combo %d, asked %d, itself %d, edit %d, list %d\n", good, asked, info.hwndCombo == combo, info.hwndItem != NULL, info.hwndList != NULL);
	info.cbSize = 4;
	SetLastError(0);
	good = GetComboBoxInfo(combo, &info);
	note("small %d", good);
	note(" %lu\n", GetLastError());
	DestroyWindow(combo);
	SetLastError(0);
	int size = LoadStringA(GetModuleHandleW(NULL), 77, text, sizeof text);
	note("string %d", size);
	note(" %lu\n", GetLastError());
	SetLastError(0);
	size = LoadStringW(GetModuleHandleW(NULL), 77, wide, ARRAYSIZE(wide));
	note("wide string %d", size);
	note(" %lu\n", GetLastError());
	size = LoadStringA(GetModuleHandleW(NULL), 77, text, 0);
	note("no room %d\n", size);
	WCHAR path[MAX_PATH];
	GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	DWORD done = 7;
	SetLastError(0);
	good = ReadFile(file, (void *)(UINT_PTR)0x10, 16, &done, NULL);
	note("read into nothing %d", good);
	note(" %lu\n", GetLastError());
	CloseHandle(file);
	measured_end();
}
