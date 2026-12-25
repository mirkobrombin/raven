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
