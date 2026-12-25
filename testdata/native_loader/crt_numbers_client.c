/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Numbers written and read by the two C runtimes of the system: msvcrt.dll, with the text the older runtimes make, and the Universal CRT. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "crt_numbers_answers.inc"
#endif

typedef __builtin_va_list list;
static int (__cdecl *older)(char *, const char *, list), (__cdecl *universal)(unsigned long long, char *, size_t, const char *, void *, list);
static int *(__cdecl *error)(void);

/* The text of one value from both runtimes. */
static void both(const char *format, ...)
{
	char text[700];
	list values;
	__builtin_va_start(values, format);
	int length = older(text, format, values);
	__builtin_va_end(values);
	note("%s: %d [%s]", format, length, text);
	__builtin_va_start(values, format);
	length = universal(0, text, sizeof text, format, NULL, values);
	__builtin_va_end(values);
	note(" %d [%s]\n", length, text);
}

static double of_bits(unsigned long long bits)
{
	union { unsigned long long bits; double value; } both = {bits};
	return both.value;
}

static void written(void)
{
	static const char *const whole[] = {"%d", "%5d", "%-5d|", "%05d", "%+d", "% d", "%+u", "% u", "%u", "%x", "%#x", "%#X", "%#10x", "%#010x", "%o", "%#o", "%#8o", "%#08o", "%.0d",
		"%.0x", "%#.0o", "%#.0x", "%.5d", "%08.5d", "%-8.5d|", "%#.8x", "%#.5o", "%hd", "%hu", "%hhd"};
	static const int values[] = {0, 1, -1, 30071, -70000};
	static const char *const real[] = {"%f", "%e", "%g", "%.0f", "%.1f", "%.2f", "%.3e", "%.0e", "%.0g", "%.20f", "%.20e", "%.17g", "%.25g", "%#g", "%#.0f", "%#.0e", "%G", "%E", "%012.3f",
		"%-14.2e|", "%+.3g", "% .3f"};
	static const double numbers[] = {0, 1, 0.5, 1.5, 2.5, 0.1, 2.675, 9.995, 99999.95, 1234567, 1e-5, 1e-10, 6.02e23, 1e100, 1.7976931348623157e308, 5e-324, -1.25, 1.0 / 3};
	static const unsigned long long names[] = {0x7ff0000000000000, 0xfff0000000000000, 0x7ff8000000000000, 0xfff8000000000000, 0xfff8000000000001};
	for (int format = 0; format < (int)ARRAYSIZE(whole); ++format)
		for (int value = 0; value < (int)ARRAYSIZE(values); ++value)
			both(whole[format], values[value]);
	for (int format = 0; format < (int)ARRAYSIZE(real); ++format) {
		for (int value = 0; value < (int)ARRAYSIZE(numbers); ++value)
			both(real[format], numbers[value]);
		for (int value = 0; value < (int)ARRAYSIZE(names); ++value)
			both(real[format], of_bits(names[value]));
	}
	both("%p", (void *)0xabcdef);
	both("%#p", (void *)0xabcdef);
	both("%20p", (void *)0xabcdef);
	both("%-20p|", (void *)0xabcdef);
	both("%.3p", (void *)0xabcdef);
	both("%I64x", 0x123456789abcdefULL);
	both("%#llo", 0x123456789abcdefULL);
	both("%+lld", -5LL);
}
