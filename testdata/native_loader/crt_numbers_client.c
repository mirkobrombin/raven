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

static void read_from(const char *library)
{
	static const char *const texts[] = {"0", "12", "  -12x", "+7", "", "abc", "-", "2147483647", "2147483648", "-2147483648", "-2147483649", "4294967295", "4294967296", "-1", "-4294967295",
		"-4294967296", "99999999999999999999", "-99999999999999999999", "9223372036854775807", "9223372036854775808", "-9223372036854775808", "-9223372036854775809",
		"18446744073709551615", "18446744073709551616", "0x10", "0x", "0xg", "010", "08", "zz", "\v\f 5"};
	static const int bases[] = {0, 8, 10, 16, 36};
	static const char *const reals[] = {"0", "1.5", "-2.25e3x", ".5", "5.", ".", "e5", "1e", "1e+", "1e400", "-1e400", "1e-400", "-1e-400", "0e-400", "1e-310", "4.9e-324", "2e-324", "1e308",
		"1.7976931348623159e308", "  7 ", "+3", "0x10", "inf", "nan"};
	const HMODULE module = LoadLibraryA(library);
	long (__cdecl *const to_long)(const char *, char **, int) = (void *)GetProcAddress(module, "strtol");
	unsigned long (__cdecl *const to_unsigned)(const char *, char **, int) = (void *)GetProcAddress(module, "strtoul");
	long long (__cdecl *const to_longer)(const char *, char **, int) = (void *)GetProcAddress(module, "_strtoi64");
	unsigned long long (__cdecl *const to_unsigned_longer)(const char *, char **, int) = (void *)GetProcAddress(module, "_strtoui64");
	long (__cdecl *const wide_to_long)(const WCHAR *, WCHAR **, int) = (void *)GetProcAddress(module, "wcstol");
	double (__cdecl *const to_double)(const char *, char **) = (void *)GetProcAddress(module, "strtod");
	int (__cdecl *const to_int)(const char *) = (void *)GetProcAddress(module, "atoi");
	error = (void *)GetProcAddress(module, "_errno");
	note("%s %d\n", library, to_long && to_unsigned && to_longer && to_unsigned_longer && wide_to_long && to_double && to_int && error);
	for (int text = 0; text < (int)ARRAYSIZE(texts); ++text) {
		WCHAR wide[32], *wide_end;
		char *end;
		for (int base = 0; base < (int)ARRAYSIZE(bases); ++base) {
			note("%s in %d:", texts[text], bases[base]);
			*error() = 0;
			const long one = to_long(texts[text], &end, bases[base]);
			note(" %d %d %d", one, (int)(end - texts[text]), *error());
			*error() = 0;
			const unsigned long two = to_unsigned(texts[text], &end, bases[base]);
			note(" %u %d %d", two, (int)(end - texts[text]), *error());
			*error() = 0;
			const long long three = to_longer(texts[text], &end, bases[base]);
			note(" %x%08x %d %d", (UINT)(three >> 32), (UINT)three, (int)(end - texts[text]), *error());
			*error() = 0;
			const unsigned long long four = to_unsigned_longer(texts[text], &end, bases[base]);
			note(" %x%08x %d %d\n", (UINT)(four >> 32), (UINT)four, (int)(end - texts[text]), *error());
		}
		MultiByteToWideChar(CP_ACP, 0, texts[text], -1, wide, ARRAYSIZE(wide));
		*error() = 0;
		const long one = wide_to_long(wide, &wide_end, 10);
		note("wide %d %d %d", one, (int)(wide_end - wide), *error());
		*error() = 0;
		note(" int %d", to_int(texts[text]));
		note(" %d\n", *error());
	}
	for (int text = 0; text < (int)ARRAYSIZE(reals); ++text) {
		union { double value; UINT words[2]; } read;
		char *end;
		*error() = 0;
		read.value = to_double(reals[text], &end);
		note("real %s: %08x%08x %d %d\n", reals[text], read.words[1], read.words[0], (int)(end - reals[text]), *error());
	}
}

static void dates(const char *library)
{
	static const char *const formats[] = {"%d %#d", "%H %#H", "%I %#I", "%j %#j", "%m %#m", "%M %#M", "%S %#S", "%y %#y", "%Y %#Y", "%c", "%#c", "%x", "%#x", "%X", "%#X", "%U %W %w", "%#U %#W %#w", "%a %A %b %B %p", "%%",
		"%C", "%D", "%e", "%F", "%g", "%G", "%h", "%n", "%R", "%t", "%T", "%u", "%V", "%r"};
	static const struct { int sec, min, hour, mday, mon, year, wday, yday, isdst, room[2]; } when = {9, 7, 3, 4, 6, 99, 0, 184, 0}, first = {59, 59, 23, 1, 0, 105, 6, 0, 0};
	const HMODULE module = LoadLibraryA(library);
	size_t (__cdecl *const text_of)(char *, size_t, const char *, const void *) = (void *)GetProcAddress(module, "strftime");
	const BOOL newer = lstrcmpA(library, "msvcrt.dll") != 0;
	note("%s\n", library);
	/* The last ones are of the Universal CRT alone; the older runtime ends the program over them. */
	for (int format = 0; format < (newer ? (int)ARRAYSIZE(formats) : 19); ++format) {
		char text[128] = "";
		note("date %s:", formats[format]);
		note(" %d [", (int)text_of(text, sizeof text, formats[format], &when));
		note("%s]", text);
		*text = 0;
		note(" %d [", (int)text_of(text, sizeof text, formats[format], &first));
		note("%s]\n", text);
	}
}

/* The registers a function with a frame of its own gets when it asks for them, against its own frame. */
static __attribute__((noinline, optimize("no-omit-frame-pointer"))) void captured(void)
{
	CONTEXT context;
	RtlCaptureContext(&context);
	void **const frame = __builtin_frame_address(0);
#ifdef _WIN64
	note("captured own %d", context.Rip > (ULONG_PTR)captured && context.Rip < (ULONG_PTR)captured + 0x200);
#else
	note("captured own %d", context.Eip > (ULONG_PTR)captured && context.Eip < (ULONG_PTR)captured + 0x200);
	note(" from the caller %d %d %d", context.Eip == (ULONG_PTR)frame[1], context.Ebp == (ULONG_PTR)frame[0], context.Esp == (ULONG_PTR)(frame + 2));
#endif
	note(" flags %x\n", (int)context.ContextFlags);
	(void)frame;
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	older = (void *)GetProcAddress(LoadLibraryA("msvcrt.dll"), "vsprintf");
	universal = (void *)GetProcAddress(LoadLibraryA("ucrtbase.dll"), "__stdio_common_vsprintf");
	if (!older || !universal)
		return 1;
	written();
	read_from("msvcrt.dll");
	read_from("ucrtbase.dll");
	dates("msvcrt.dll");
	dates("ucrtbase.dll");
	captured();
	measured_end();
	return 0;
}
