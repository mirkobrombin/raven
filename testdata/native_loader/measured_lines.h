/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What a library answers, written down line by line and held against what Windows' own answered to the same calls. A line's sum stands for it, and
 * zero for one that nobody expects to be the same. With SHOW_LINES the lines are shown instead. */
#pragma once
#include <stdarg.h>
#include <windows.h>

static char measured_text[1 << 17];
static UINT measured_size, measured_line, measured_good, measured_bad;
static const UINT *measured_sums;
static UINT measured_count;

static void say(const char *text, int length)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, length, &done, NULL);
}

static void measure_line(void)
{
#ifdef SHOW_LINES
	say(measured_text, measured_size);
#else
	UINT sum = 2166136261u;
	for (UINT index = 0; index < measured_size; ++index)
		sum = (sum ^ (BYTE)measured_text[index]) * 16777619u;
	const UINT expected = measured_line < measured_count ? measured_sums[measured_line] : 1;
	if (expected && expected != sum) {
		char where[32];
		++measured_bad;
		say(where, wsprintfA(where, "FAIL line %d: ", measured_line + 1));
		say(measured_text, measured_size);
	} else
		++measured_good;
#endif
	++measured_line;
	measured_size = 0;
}

static void note(const char *format, ...)
{
	char text[1025];
	va_list values;
	va_start(values, format);
	const int length = wvsprintfA(text, format, values);
	va_end(values);
	for (int index = 0; index < length; ++index) {
		if (measured_size < sizeof measured_text)
			measured_text[measured_size++] = text[index];
		if (text[index] == '\n')
			measure_line();
	}
}

static void measured_end(void)
{
	char text[64];
#ifndef SHOW_LINES
	if (measured_line != measured_count)
		say(text, wsprintfA(text, "FAIL %d lines of %d\n", measured_line, measured_count));
	else if (!measured_bad)
		say(text, wsprintfA(text, "%d checks passed\n", measured_good));
#else
	(void)text;
#endif
	ExitProcess(0);
}
