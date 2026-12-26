/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the C runtimes of the system answer to arguments that make no sense or do not fit: what comes back, errno, whether the handler of
 * invalid parameters is called, and what is left in the caller's buffer. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "crt_refusals_answers.inc"
#endif

static HMODULE runtime;
static int *(__cdecl *error_place)(void);
/* The last byte stays zero, for a text that nothing ends. */
static char buffer[97];
static char other[96];
static int fired;
static CONTEXT back;
static BOOL older;
static volatile LONG guarded, faulted;
#ifdef __i386__
/* The list of a thread's exception handlers, which a function that is left half way has added to. */
static DWORD handlers;
#endif

static void __cdecl refused(const wchar_t *what, const wchar_t *function, const wchar_t *file, unsigned line, UINT_PTR reserved) { ++fired; }

static LONG WINAPI caught(EXCEPTION_POINTERS *given)
{
	if (!guarded || given->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
		return EXCEPTION_CONTINUE_SEARCH;
	guarded = 0;
	faulted = 1;
	*given->ContextRecord = back;
#ifdef __i386__
	__writefsdword(0, handlers);
#endif
	return EXCEPTION_CONTINUE_EXECUTION;
}

/* What the call changed in the buffer, up to the last changed byte. */
static void show_buffer(char *out)
{
	int last = -1, at, to = 0;
	for (at = 0; at < (int)sizeof buffer - 1; ++at)
		if (buffer[at] != 'x')
			last = at;
	for (at = 0; at <= last && to < 400; ++at) {
		if (buffer[at] > 32 && buffer[at] < 127)
			out[to++] = buffer[at];
		else
			to += wsprintfA(out + to, "\\%x", (BYTE)buffer[at]);
	}
	out[to] = 0;
}

typedef UINT_PTR (__cdecl *any)(UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR);

/* Calls a function by name; the kind says how to show what comes back: i for a number, p for a pointer, v for nothing. The buffer holds x, or what
 * is given to start with. */
static UINT_PTR ask(char kind, const char *start, const char *name, UINT_PTR a, UINT_PTR b, UINT_PTR c, UINT_PTR d, UINT_PTR e, UINT_PTR f)
{
	const any function = (any)GetProcAddress(runtime, name);
	static UINT_PTR result;
	char shown[500], value[40] = "";
	int at;
	if (!function) {
		note("%s absent\n", name);
		return 0;
	}
	for (at = 0; at < (int)sizeof buffer - 1; ++at)
		buffer[at] = 'x';
	for (at = 0; start && (at == 0 || start[at - 1]); ++at)
		buffer[at] = start[at];
	*error_place() = 777;
	fired = 0;
	faulted = 0;
	result = 0;
#ifdef __i386__
	handlers = __readfsdword(0);
#endif
	RtlCaptureContext(&back);
	if (!faulted) {
		guarded = 1;
		result = function(a, b, c, d, e, f);
		guarded = 0;
	}
	/* No call leaves the unit of floating point numbers set otherwise. */
	unsigned short control;
	static unsigned short control_before = 0;
	__asm__ volatile("fnstcw %0" : "=m"(control));
	if (control_before && control != control_before)
		note("control %x\n", control);
	control_before = control;
	if (kind == 'i')
		wsprintfA(value, "%d", (int)result);
	else if (kind == 'p')
		lstrcpyA(value, !result ? "null" : result - (UINT_PTR)buffer < sizeof buffer ? "in" : "out");
	if (kind == 'p' && result - (UINT_PTR)buffer < sizeof buffer)
		wsprintfA(value + lstrlenA(value), "+%d", (int)(result - (UINT_PTR)buffer));
	show_buffer(shown);
	at = *error_place();
	note("%s %s%s errno %d fired %d [%s]\n", name, faulted ? "fault " : "", value, at, older ? 0 : fired, shown);
	return result;
}

#define V(x) ((UINT_PTR)(x))
#define SIX(a, b, c, d, e, f, ...) V(a), V(b), V(c), V(d), V(e), V(f)
#define I(name, ...) ask('i', NULL, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define P(name, ...) ask('p', NULL, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define IS(start, name, ...) ask('i', start, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define PS(start, name, ...) ask('p', start, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define N(name, ...) ask('v', NULL, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define NS(start, name, ...) ask('v', start, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define TEXT_OF(p) ((p) ? (const char *)(p) : "(null)")

static void texts(void)
{
	static size_t length;
	static char *next;
	I("strcpy_s", buffer, 4, "abc"); I("strcpy_s", buffer, 3, "abc"); I("strcpy_s", buffer, 0, "abc"); I("strcpy_s", NULL, 4, "abc"); I("strcpy_s", buffer, 4, NULL);
	I("wcscpy_s", buffer, 4, L"abc"); I("wcscpy_s", buffer, 3, L"abc"); I("wcscpy_s", buffer, 4, NULL); I("wcscpy_s", NULL, 4, L"abc");
	IS("ab", "strcat_s", buffer, 6, "cde"); IS("ab", "strcat_s", buffer, 5, "cde"); IS("ab", "strcat_s", buffer, 2, "c"); IS("ab", "strcat_s", buffer, 6, NULL);
	I("strcat_s", NULL, 6, "a"); I("strcat_s", buffer, 4, "a"); I("strcat_s", buffer, 0, "a");
	I("strncpy_s", buffer, 4, "abcdef", 3); I("strncpy_s", buffer, 4, "abcdef", 4); I("strncpy_s", buffer, 4, "abcdef", -1); I("strncpy_s", buffer, 4, NULL, 2);
	I("strncpy_s", buffer, 4, NULL, 0); I("strncpy_s", NULL, 0, NULL, 0); I("strncpy_s", NULL, 4, "a", 1); I("strncpy_s", buffer, 0, "a", 1); I("strncpy_s", buffer, 4, "abc", 0);
	IS("ab", "strncat_s", buffer, 6, "cdefg", 3); IS("ab", "strncat_s", buffer, 5, "cdefg", 3); IS("ab", "strncat_s", buffer, 5, "cdefg", -1); IS("ab", "strncat_s", buffer, 6, NULL, 1);
	IS("ab", "strncat_s", buffer, 6, NULL, 0); IS("ab", "strncat_s", buffer, 2, "c", 0); I("strncat_s", NULL, 0, NULL, 0);
	I("wcsncpy_s", buffer, 4, L"abcdef", 3); I("wcsncpy_s", buffer, 4, L"abcdef", 4); I("wcsncpy_s", buffer, 4, L"abcdef", -1); I("wcsncpy_s", buffer, 4, NULL, 1);
	I("wcscat_s", buffer, 4, L"a"); I("wcscat_s", buffer, 4, NULL); I("wcsncat_s", buffer, 4, L"a", 1); I("wcsncat_s", NULL, 0, NULL, 0);
	I("memcpy_s", buffer, 4, "abcd", 4); I("memcpy_s", buffer, 4, "abcde", 5); I("memcpy_s", buffer, 4, NULL, 4); I("memcpy_s", NULL, 4, "abcd", 4); I("memcpy_s", NULL, 0, NULL, 0);
	I("memmove_s", buffer, 4, "abcde", 5); I("memmove_s", buffer, 4, NULL, 4); I("memmove_s", NULL, 4, "abcd", 4); I("memmove_s", buffer, 4, "abcd", 4);
	I("_memicmp", NULL, NULL, 0); I("_memicmp", NULL, "a", 1); I("_memicmp", "a", NULL, 1); I("_memicmp", "aB", "Ab", 2); I("_memicmp", "ab", "aC", 2); I("_memicmp", "ad", "aC", 2);
	I("_stricmp", NULL, "a"); I("_stricmp", "a", NULL); I("_stricmp", "ab", "AC"); I("_stricmp", "ad", "AC"); I("_strnicmp", NULL, "a", 1); I("_strnicmp", "a", "B", 0); I("_strnicmp", "a", "B", -1);
	I("_strnicmp", "a", "a", 0x7fffffff); I("_strnicmp", "a", "a", V(0x80000000u)); I("_wcsicmp", NULL, L"a"); I("_wcsicmp", L"ab", L"AC"); I("_wcsnicmp", NULL, L"a", 1); I("_wcsnicmp", L"ab", L"AC", 2);
	I("_stricoll", NULL, "a"); I("_strncoll", NULL, "a", 1); I("_strnicoll", "a", "b", -1); I("strcoll", "a", "b"); I("strcoll", NULL, "b"); I("wcscoll", NULL, L"b");
	IS("AbC", "_strlwr_s", buffer, 4); IS("AbC", "_strlwr_s", buffer, 3); I("_strlwr_s", NULL, 3); I("_strlwr_s", buffer, 0); IS("AbC", "_strupr_s", buffer, 4); IS("AbC", "_strupr_s", buffer, 3);
	PS("AbC", "_strlwr", buffer); P("_strlwr", NULL); P("_strupr", NULL); P("_wcslwr", NULL); P("_wcsupr", NULL); I("_wcslwr_s", NULL, 1); I("_wcsupr_s", buffer, 0);
	IS("abc", "_strset_s", buffer, 4, 'z'); IS("abc", "_strset_s", buffer, 3, 'z'); I("_strset_s", NULL, 3, 'z'); IS("abc", "_strnset_s", buffer, 4, 'z', 2); IS("abc", "_strnset_s", buffer, 4, 'z', 9);
	IS("abc", "_strnset_s", buffer, 3, 'z', 9); I("_strnset_s", NULL, 0, 'z', 0); PS("abc", "_strrev", buffer); P("_strrev", NULL); P("_strdup", NULL); P("_wcsdup", NULL); P("_mbsdup", NULL);
	next = NULL; PS("a,b", "strtok_s", buffer, ",", &next); P("strtok_s", NULL, ",", NULL); P("strtok_s", NULL, ",", &next); next = NULL; P("strtok_s", NULL, ",", &next); P("strtok_s", buffer, NULL, &next);
	P("strtok", NULL, ","); PS("a b", "strtok", buffer, " "); P("wcstok_s", NULL, L",", NULL);
	I("strnlen", "abc", 2); I("strnlen", "abc", 9); I("wcsnlen", L"abc", 2); I("wcsnlen", L"abc", 9); I("strcspn", "abc", "c"); I("_strnextc", "a");
	I("strerror_s", buffer, 96, 0); I("strerror_s", buffer, 96, 2); I("strerror_s", buffer, 5, 2); I("strerror_s", buffer, 1, 2); I("strerror_s", buffer, 0, 2); I("strerror_s", NULL, 5, 2);
	I("strerror_s", buffer, 96, -1); I("strerror_s", buffer, 96, 999); I("_strerror_s", buffer, 96, NULL); I("_strerror_s", buffer, 96, "hey"); I("_strerror_s", buffer, 8, "hey"); I("_strerror_s", NULL, 8, "hey");
	I("_strerror_s", buffer, 96, ""); I("_wcserror_s", buffer, 40, 2); I("_wcserror_s", NULL, 40, 2); I("__wcserror_s", buffer, 40, L"hey"); I("__wcserror_s", buffer, 40, NULL);
	I("mbstowcs_s", &length, buffer, 4, "abc", 9); note("length %d\n", (int)length); I("mbstowcs_s", &length, buffer, 3, "abc", 9); note("length %d\n", (int)length);
	I("mbstowcs_s", &length, buffer, 3, "abc", -1); note("length %d\n", (int)length); I("mbstowcs_s", &length, NULL, 0, "abc", 9); note("length %d\n", (int)length);
	I("mbstowcs_s", NULL, buffer, 4, "abc", 9); I("mbstowcs_s", &length, buffer, 0, "abc", 9); I("mbstowcs_s", &length, buffer, 4, NULL, 9); I("mbstowcs_s", &length, NULL, 4, "abc", 9); I("mbstowcs_s", &length, buffer, 4, "abc", 2);
	I("wcstombs_s", &length, buffer, 4, L"abc", 9); note("length %d\n", (int)length); I("wcstombs_s", &length, buffer, 3, L"abc", 9); note("length %d\n", (int)length);
	I("wcstombs_s", &length, buffer, 3, L"abc", -1); note("length %d\n", (int)length); I("wcstombs_s", &length, NULL, 0, L"abc", 9); note("length %d\n", (int)length);
	I("wcstombs_s", NULL, buffer, 4, L"abc", 9); I("wcstombs_s", &length, buffer, 0, L"abc", 9); I("wcstombs_s", &length, buffer, 4, NULL, 9); I("wcstombs_s", &length, buffer, 4, L"abc", 2);
	I("mbstowcs", buffer, "abc", 2); I("mbstowcs", NULL, "abc", 0); I("mbstowcs", buffer, NULL, 2); I("wcstombs", buffer, L"abc", 2); I("wcstombs", NULL, L"abc", 0); I("wcstombs", buffer, NULL, 2);
	I("wcstombs", buffer, L"a\x4e00", 4); I("wctomb", buffer, 0x4e00); I("wctomb", NULL, 'a'); I("wctomb_s", &length, buffer, 4, 'a'); I("wctomb_s", &length, buffer, 4, 0x4e00); I("wctomb_s", &length, NULL, 4, 'a'); I("wctomb_s", &length, NULL, 0, 'a');
	I("wctomb_s", &length, buffer, 0, 'a'); I("mbtowc", buffer, "ab", 1); I("mbtowc", buffer, "ab", 0); I("mbtowc", buffer, NULL, 1); I("mblen", "ab", 1); I("mblen", "", 1); I("mblen", NULL, 0); I("mblen", "ab", 0);
}

static int __cdecl by_bytes(const void *one, const void *two) { return *(const char *)one - *(const char *)two; }
static int __cdecl with_context(void *context, const void *one, const void *two) { return *(const char *)one - *(const char *)two; }

static void numbers(void)
{
	static int point, sign;
	static double half = 0.5, big = 1234.5678;
	I("_itoa_s", 123, buffer, 4, 10); I("_itoa_s", 123, buffer, 3, 10); I("_itoa_s", -5, buffer, 3, 10); I("_itoa_s", -5, buffer, 9, 16); I("_itoa_s", 5, buffer, 9, 1); I("_itoa_s", 5, buffer, 9, 37); I("_itoa_s", 5, buffer, 0, 10);
	I("_itoa_s", 5, NULL, 9, 10); I("_itow_s", 123, buffer, 4, 10); I("_itow_s", 123, buffer, 3, 10); I("_itow_s", 5, NULL, 9, 10); I("_ultoa_s", -1, buffer, 40, 2); I("_ultoa_s", 7, buffer, 1, 10); I("_ultow_s", 7, buffer, 1, 10);
	P("_itoa", 35, buffer, 36); P("_itoa", -35, buffer, 10); P("_ultoa", -1, buffer, 16); P("_ltow", -7, buffer, 10);
	I("strtol", "12x", NULL, 10); I("strtol", NULL, NULL, 10); I("strtol", "12", NULL, 1); I("strtol", "12", NULL, 37); I("strtol", "99999999999", NULL, 10); I("strtol", "-99999999999", NULL, 10); I("strtol", "0x1f", NULL, 0); I("strtol", "zz", NULL, 36);
	I("strtoul", "-1", NULL, 10); I("strtoul", "99999999999", NULL, 10); I("strtoul", NULL, NULL, 10); I("wcstol", NULL, NULL, 10); I("wcstol", L"12", NULL, 1); I("atoi", NULL); I("atoi", "99999999999"); I("atoi", " -7x"); I("_wtoi", NULL); I("atol", NULL);
	I("_ecvt_s", buffer, 0, 0, 0, 0, 0); I("_gcvt_s", NULL, 9, 0, 0, 3);
	P("bsearch", "c", "abcd", 4, 1, by_bytes); P("bsearch", "c", NULL, 4, 1, by_bytes); P("bsearch", "c", "abcd", 4, 1, NULL); P("bsearch", "c", "abcd", 4, 0, by_bytes); P("bsearch", "c", NULL, 0, 1, by_bytes); P("bsearch", NULL, "abcd", 4, 1, NULL);
	P("bsearch_s", "c", "abcd", 4, 1, with_context); P("bsearch_s", "c", NULL, 4, 1, with_context); NS("dcba", "qsort", buffer, 4, 1, by_bytes); N("qsort", NULL, 4, 1, by_bytes); NS("dcba", "qsort", buffer, 4, 1, NULL); NS("dcba", "qsort", buffer, 4, 0, by_bytes);
	NS("dcba", "qsort_s", buffer, 4, 1, with_context); N("qsort_s", NULL, 4, 1, with_context); N("qsort_s", NULL, 0, 1, with_context); NS("dcba", "qsort_s", buffer, 4, 0, with_context); NS("dcba", "qsort_s", buffer, 4, 1, NULL);
	static unsigned four = 4; P("_lfind_s", "c", "abcd", &four, 1, with_context); P("_lfind_s", "c", "abcd", NULL, 1, with_context); P("_lfind_s", "c", NULL, &four, 1, with_context); P("_lfind_s", NULL, "abcd", &four, 1, with_context); P("_lfind_s", "c", "abcd", &four, 0, with_context); P("_lfind_s", "c", "abcd", &four, 1, NULL);
	I("rand_s", NULL); I("_controlfp_s", NULL, 0, 0); I("_controlfp_s", &point, 0, 0xffffffff); I("_controlfp_s", &point, 0x9001f, 0xffffffff); I("_get_errno", NULL); I("_set_errno", 5); I("_get_doserrno", NULL); I("_set_doserrno", 5); I("abs", -5); I("isalpha", 'a'); I("isalpha", -1); I("toupper", 'a'); I("toupper", 300); I("tolower", -1);
	(void)sign; (void)half; (void)big;
}

static void environment(void)
{
	static size_t length;
	static char *copy;
	char ***(__cdecl *environ_place)(void) = (void *)GetProcAddress(runtime, "__p__environ");
	char *(__cdecl *get)(const char *) = (void *)GetProcAddress(runtime, "getenv");
	int (__cdecl *put)(const char *) = (void *)GetProcAddress(runtime, "_putenv");
	I("_putenv", "raven_one=first"); P("getenv", "raven_one"); note("one %s\n", TEXT_OF(get("RAVEN_ONE")));
	I("_putenv", "raven_one"); I("_putenv", "=x"); I("_putenv", NULL); I("_putenv", ""); I("_putenv", "raven_one="); P("getenv", "raven_one"); I("_putenv", "raven_none="); P("getenv", NULL); P("getenv", "");
	I("_putenv_s", "raven_two", "second"); I("_putenv_s", "raven_two", NULL); I("_putenv_s", NULL, "x"); I("_putenv_s", "", "x"); I("_putenv_s", "a=b", "x"); I("_putenv_s", "raven_eq", "a=b"); note("eq %s\n", TEXT_OF(get("raven_eq")));
	I("_wputenv_s", L"raven_two", NULL); I("_wputenv_s", NULL, L"x"); I("_wputenv_s", L"a=b", L"x"); I("_wputenv_s", L"raven_three", L"third"); note("three %s\n", TEXT_OF(get("raven_three")));
	I("getenv_s", &length, buffer, 96, "raven_two"); note("length %d\n", (int)length); I("getenv_s", &length, buffer, 6, "raven_two"); note("length %d\n", (int)length); I("getenv_s", &length, NULL, 0, "raven_two"); note("length %d\n", (int)length);
	I("getenv_s", &length, buffer, 96, "raven_none"); note("length %d\n", (int)length); I("getenv_s", &length, buffer, 96, NULL); note("length %d\n", (int)length); I("getenv_s", NULL, buffer, 96, "raven_two"); I("getenv_s", &length, NULL, 5, "raven_two"); I("getenv_s", &length, buffer, 0, "raven_two");
	I("_wgetenv_s", &length, buffer, 40, L"raven_two"); note("length %d\n", (int)length); I("_wgetenv_s", &length, buffer, 40, NULL); I("_wgetenv_s", &length, buffer, 3, L"raven_two"); P("_wgetenv", L"raven_two"); P("_wgetenv", NULL);
	lstrcpyA(other, "kept"); copy = other; I("_dupenv_s", &copy, &length, "raven_two"); {
		note("copy %s", TEXT_OF(copy));
		note(" %d", (int)length);
		note("\n");
	} copy = other; I("_dupenv_s", &copy, &length, "raven_none"); {
		note("copy %s", TEXT_OF(copy));
		note(" %d", (int)length);
		note("\n");
	}
	copy = other; I("_dupenv_s", &copy, NULL, "raven_two"); I("_dupenv_s", NULL, &length, "raven_two"); I("_dupenv_s", &copy, &length, NULL);
	SetEnvironmentVariableA("raven_outside", "seen"); P("getenv", "raven_outside");
	{ char left[20] = ""; {
		note("process has %d", (int)GetEnvironmentVariableA("raven_two", left, 20));
		note(" %s", left);
		note("\n");
	} }
	if (!environ_place || older) return;
	put("raven_cat="); put("raven_dog=");
	int count = 0;
	while ((*environ_place())[count]) ++count;
	put("raven_cat=mew");
	char *first = (*environ_place())[count], *found = get("raven_cat");
	note("placed %s", TEXT_OF(first));
	note(" %d", (int)(found - first));
	note("\n"); put("raven_dog=bark"); found = get("raven_dog");
	note("stays %d", first == (*environ_place())[count]);
	note(" second %s", TEXT_OF((*environ_place())[count + 1]));
	note(" %d", (int)(found - (*environ_place())[count + 1]));
	note("\n");
	put("raven_cat=purr"); {
		note("changed %s", TEXT_OF((*environ_place())[count]));
		note(" %d", (*environ_place())[count] == first);
		note("\n");
	} put("raven_cat=");
	note("gone %s", TEXT_OF((*environ_place())[count]));
	note(" %d", (*environ_place())[count + 1] == NULL);
	note("\n"); put("raven_dog=");
}

static void blocks(void)
{
	void *(__cdecl *give)(size_t, size_t) = (void *)GetProcAddress(runtime, "_aligned_malloc"), *(__cdecl *give_at)(size_t, size_t, size_t) = (void *)GetProcAddress(runtime, "_aligned_offset_malloc");
	void (__cdecl *take)(void *) = (void *)GetProcAddress(runtime, "_aligned_free"); size_t (__cdecl *size)(void *, size_t, size_t) = (void *)GetProcAddress(runtime, "_aligned_msize");
	static const struct { size_t size, alignment, offset; } all[] = {{256, 16, 0}, {256, 512, 0}, {256, 512, 8}, {256, 512, 255}, {256, 512, 256}, {256, 512, 300}, {256, 0, 0}, {256, 1, 0}, {256, 2, 1}, {256, 3, 0}, {0, 16, 0}, {0, 16, 4}, {5, 64, 3}};
	for (int i = 0; i < ARRAYSIZE(all); ++i) {
		*error_place() = 777; fired = 0;
		char *made = give_at(all[i].size, all[i].alignment, all[i].offset); const int error = *error_place();
		const size_t mask = all[i].alignment ? all[i].alignment - 1 : 0, bytes = made && size ? size(made, all[i].alignment, all[i].offset) : 0;
		note("offset %d %d %d: %d aligned %d errno %d fired %d size %d\n", (int)all[i].size, (int)all[i].alignment, (int)all[i].offset, made != NULL, made && !((UINT_PTR)(made + all[i].offset) & mask), error, fired, (int)bytes);
		if (made) take(made);
	}
	for (int i = 0; i < ARRAYSIZE(all); ++i) {
		*error_place() = 777; fired = 0;
		char *made = give(all[i].size, all[i].alignment); const int error = *error_place(); const size_t bytes = made && size ? size(made, all[i].alignment, 0) : 0;
		note("aligned %d %d: %d errno %d fired %d size %d\n", (int)all[i].size, (int)all[i].alignment, made != NULL, error, fired, (int)bytes);
		if (made) take(made);
	}
	void *made = give(100, 32); P("_aligned_realloc", made, 0, 32); made = give(100, 32); P("_aligned_realloc", made, 50, 64); P("_aligned_realloc", NULL, 10, 16); P("_aligned_realloc", NULL, 0, 16); P("_aligned_offset_realloc", NULL, 10, 16, 20); I("_aligned_msize", NULL, 16, 0);
	I("_msize", NULL); P("_recalloc", NULL, 4, 4); P("_recalloc", NULL, -1, 4); P("calloc", -1, 4); P("malloc", V(-1) / 2); P("malloc", 0); P("realloc", NULL, 0); P("_expand", NULL, 4); I("_set_new_mode", 0); I("_query_new_mode", 0); I("_heapchk", 0); I("_heapmin", 0); N("free", NULL);
}

static void parts(const char *path, char *drive, size_t drive_room, char *folder, size_t folder_room, char *name, size_t name_room, char *ending, size_t ending_room)
{
	int (__cdecl *split)(const char *, char *, size_t, char *, size_t, char *, size_t, char *, size_t) = (void *)GetProcAddress(runtime, "_splitpath_s");
	char shown[500];
	if (!split) {
		note("_splitpath_s absent\n");
		return;
	}
	for (int at = 0; at < (int)sizeof buffer - 1; ++at)
		buffer[at] = 'x';
	*error_place() = 777;
	fired = 0;
	const int result = split(path, drive, drive_room, folder, folder_room, name, name_room, ending, ending_room), error = *error_place();
	show_buffer(shown);
	note("_splitpath_s %d errno %d fired %d [%s]\n", result, error, fired, shown);
}

static void files(void)
{
	static struct { int all[40]; } state;
	static void *stream;
	I("fopen_s", NULL, "raven_none.txt", "r"); I("fopen_s", &stream, NULL, "r"); I("fopen_s", &stream, "raven_none.txt", NULL); stream = (void *)1; I("fopen_s", &stream, "raven_none.txt", "r"); note("stream %d\n", stream == NULL); I("fopen_s", &stream, "", "r");
	P("fopen", NULL, "r"); P("fopen", "raven_none.txt", NULL); P("fopen", "raven_none.txt", ""); P("fopen", "raven_none.txt", "q"); P("fopen", "raven_none.txt", "r"); P("fopen", "", "r"); P("_wfopen", NULL, L"r"); P("_fsopen", "raven_none.txt", "r", 0x20);
	I("fclose", NULL); I("fread", NULL, 1, 1, NULL); I("fread", buffer, 0, 1, NULL); I("fread", buffer, 1, 1, NULL); I("fwrite", NULL, 0, 0, NULL); I("fwrite", "a", 1, 1, NULL); I("fseek", NULL, 0, 0); I("ftell", NULL); I("fgetc", NULL); I("fputc", 'a', NULL); I("ungetc", 'a', NULL);
	P("fgets", NULL, 1, NULL); P("fgets", buffer, 4, NULL); I("fputs", "a", NULL); I("feof", NULL); I("ferror", NULL); N("clearerr", NULL); I("_fileno", NULL); I("setvbuf", NULL, NULL, 0, 0); I("fgetpos", NULL, NULL); N("rewind", NULL); P("freopen", "a", "r", NULL); I("_fclose_nolock", NULL);
	I("_open", NULL, 0); I("_open", "raven_none.txt", 0); I("_open", "raven_none.txt", 3); I("_sopen_s", NULL, "raven_none.txt", 0, 0x40, 0); I("_sopen_s", &state, NULL, 0, 0x40, 0); I("_sopen_s", &state, "raven_none.txt", 0, 0x40, 0); note("handle %d\n", state.all[0]); I("_sopen_s", &state, "raven_none.txt", 0x100, 0x40, 1);
	I("_close", -1); I("_close", 99); I("_close", 5000); I("_read", -1, buffer, 1); I("_read", 99, buffer, 1); I("_write", -1, "a", 1); I("_write", 99, "a", 1); I("_lseek", -1, 0, 0); I("_lseek", 99, 0, 0); I("_isatty", -1); I("_isatty", 99); I("_isatty", 5000); I("_commit", -1); I("_commit", 99); I("_dup", -1); I("_dup", 99); I("_dup2", 99, 5); I("_dup2", 0, -1);
	I("_get_osfhandle", -1); I("_get_osfhandle", 99); I("_get_osfhandle", 5000); I("_tell", -1); I("_eof", -1); I("_eof", 99); I("_filelength", -1); I("_filelength", 99); I("_chsize", -1, 0); I("_chsize_s", 99, 0, 0); I("_setmode", -1, 0x4000); I("_setmode", 99, 0x4000); I("_setmode", 0, 5); I("_locking", -1, 0, 0); I("_fstat64", -1, &state); I("_fstat64", 99, &state); I("_fstat64", 0, NULL);
	I("_access", NULL, 0); I("_access", "raven_none.txt", 0); I("_access", "raven_none.txt", 8); I("_access_s", NULL, 0); I("_access_s", "raven_none.txt", 0); I("_access_s", "raven_none.txt", 9); I("_chmod", NULL, 0); I("_chmod", "raven_none.txt", 0); I("_mkdir", NULL); I("_mkdir", ""); I("_rmdir", NULL); I("_rmdir", "raven_none"); I("_chdir", NULL); I("_chdir", "raven_none"); I("_chdir", "");
	I("_unlink", NULL); I("_unlink", "raven_none.txt"); I("remove", NULL); I("remove", "raven_none.txt"); I("rename", NULL, "a"); I("rename", "raven_none.txt", "raven_other.txt"); I("rename", "raven_none.txt", NULL); I("_stat64", NULL, &state); I("_stat64", "raven_none.txt", &state); I("_stat64", "raven*.txt", &state); I("_stat64", "raven_none.txt", NULL); I("_wstat64", NULL, &state);
	I("_findfirst64", NULL, &state); I("_findfirst64", "raven_none.txt", NULL); I("_findfirst64", "raven_none.txt", other); I("_findnext64", -1, other); I("_findclose", -1); I("_chdrive", 0); I("_chdrive", 27); I("_chdrive", 9);
	P("_fullpath", buffer, "c:\\a\\..\\b.txt", 96); P("_fullpath", buffer, "c:\\a\\b.txt", 5); P("_fullpath", buffer, "c:\\a\\b.txt", 0); P("_fullpath", NULL, "c:\\a\\b.txt", 0); P("_fullpath", NULL, NULL, 0); P("_getcwd", buffer, 1); P("_getcwd", NULL, 0); P("_getcwd", NULL, -1); P("_getdcwd", 30, buffer, 90); P("_getdcwd", 9, buffer, 90); P("_wgetcwd", buffer, 1);
	SetCurrentDirectoryW(L"C:\\Windows"); P("_getcwd", buffer, 96); P("_getdcwd", 0, buffer, 96); P("_getdcwd", 3, buffer, 96); P("_fullpath", buffer, NULL, 96); P("_fullpath", buffer, "", 96); P("_fullpath", buffer, "x", 96); P("_fullpath", buffer, ".", 96); P("_fullpath", buffer, "\\x", 96); I("_getdrive", 0); P("_wfullpath", buffer, NULL, 40); P("_wfullpath", buffer, L"", 40);
	I("_makepath_s", buffer, 96, "c", "\\a", "b", "txt"); I("_makepath_s", buffer, 5, "c", "\\a", "b", "txt"); I("_makepath_s", NULL, 5, "c", "\\a", "b", "txt"); I("_makepath_s", buffer, 0, "c", "\\a", "b", "txt"); I("_makepath_s", buffer, 96, NULL, NULL, NULL, NULL); I("_makepath_s", buffer, 96, "cde:", "a/", "b", ".txt");
	parts("c:\\a\\b.txt", NULL, 0, buffer, 90, NULL, 0, NULL, 0); parts(NULL, buffer, 3, NULL, 0, NULL, 0, NULL, 0); parts("c:\\a\\b.txt", buffer, 2, NULL, 0, NULL, 0, NULL, 0); parts("c:\\a\\b.txt", buffer, 3, NULL, 0, NULL, 0, NULL, 0); parts("c:\\a\\b.txt", NULL, 3, NULL, 0, NULL, 0, NULL, 0);
	parts("c:\\a\\b.txt", buffer, 0, NULL, 0, NULL, 0, NULL, 0); parts("c:\\a\\b.txt", buffer, 3, buffer + 10, 4, buffer + 20, 2, buffer + 30, 5); parts("c:\\a\\b.txt", buffer, 3, buffer + 10, 3, buffer + 20, 2, buffer + 30, 5); parts("c:\\a\\b.txt", buffer, 3, buffer + 10, 4, buffer + 20, 2, buffer + 30, 4); parts("", buffer, 3, buffer + 10, 4, buffer + 20, 2, buffer + 30, 4);
	IS("fileXXXXXX", "_mktemp_s", buffer, 8); I("_mktemp_s", NULL, 9); P("_mktemp", NULL); I("tmpnam_s", NULL, 9); I("tmpnam_s", buffer, 0); I("tmpnam_s", buffer, 2); I("tmpfile_s", NULL); I("_umask_s", 0x100, NULL); I("_umask", 0);
	P("_popen", NULL, "r"); P("_popen", "cmd", NULL); I("_pclose", NULL); I("system", NULL); I("_pipe", NULL, 1, 1); I("_pipe", &state, 256, 0x1111111); I("_spawnl", 0, NULL, NULL); I("_execl", NULL, NULL); I("_cwait", NULL, 0, 0); N("_searchenv", "raven_none.txt", "PATH", buffer); I("_searchenv_s", "raven_none.txt", "PATH", buffer, 96); I("_searchenv_s", NULL, "PATH", buffer, 96); I("_searchenv_s", "", "PATH", buffer, 96);
	I("_get_fmode", NULL); I("_set_fmode", 5); I("_set_fmode", 0x4000); I("_set_fmode", 0x4000 << 1); I("_getmaxstdio", 0); I("_setmaxstdio", 1); I("_setmaxstdio", 600); I("_setmaxstdio", 9000); I("_getmaxstdio", 0); I("_setmaxstdio", 512);
}

static void times(void)
{
	static struct { int second, minute, hour, day, month, year, week, day_of_year, summer; } when = {5, 4, 3, 2, 1, 100, 3, 32, 0}, wrong;
	static __time64_t never = -1, zero, far_off = 0x793406fffLL + 90000;
	static const char *const formats[] = {"%a %A", "%b %B", "%c", "%d %H %I", "%j %m %M %p", "%S %U %w %W", "%x|%X", "%y %Y", "%%", "%#c", "%#x", "%#d %#m", "%C", "%D", "%e|", "%F", "%g %G", "%h", "%n|%t|", "%r", "%R", "%T", "%u", "%V", "%Ey", "%Od", "%q", "%", "abc", ""};
	I("localtime_s", NULL, &zero); I("localtime_s", &wrong, NULL); I("localtime_s", &wrong, &never); note("wrong %d %d %d\n", wrong.second, wrong.year, wrong.summer); I("_localtime64_s", &wrong, &far_off); I("_gmtime64_s", NULL, &zero); I("_gmtime64_s", &wrong, NULL); I("_gmtime64_s", &wrong, &zero); note("zero %d %d %d\n", wrong.second, wrong.year, wrong.week);
	P("_gmtime64", NULL); P("_gmtime64", &never); P("_gmtime64", &far_off); P("_localtime64", &never); P("_localtime64", NULL); I("_mktime64", NULL); I("_mkgmtime64", NULL); I("_mkgmtime64", &when); I("asctime_s", buffer, 26, &when); I("asctime_s", buffer, 25, &when); I("asctime_s", NULL, 26, &when); I("asctime_s", buffer, 26, NULL); P("asctime", NULL); P("asctime", &when);
	wrong = when; wrong.month = 12; I("asctime_s", buffer, 26, &wrong); P("asctime", &wrong); wrong = when; wrong.year = 8100; I("asctime_s", buffer, 26, &wrong); wrong = when; wrong.day = 31; I("asctime_s", buffer, 26, &wrong); I("_wasctime_s", buffer, 26, &when); I("_wasctime_s", buffer, 0, &when);
	I("_ctime64_s", buffer, 26, NULL); I("_ctime64_s", buffer, 25, &zero); I("_ctime64_s", NULL, 26, &zero); I("_ctime64_s", buffer, 26, &never); P("_ctime64", NULL); P("_ctime64", &never); I("_strdate_s", NULL, 9); I("_strdate_s", buffer, 8); I("_strtime_s", buffer, 0); I("_strtime_s", buffer, 8); I("_ftime64_s", NULL); I("_get_timezone", NULL); I("_get_daylight", NULL); I("_get_dstbias", NULL);
	for (int i = 0; i < ARRAYSIZE(formats); ++i) { note("format %s\n", formats[i]); I("strftime", buffer, 90, formats[i], &when); }
	I("strftime", buffer, 3, "%Y", &when); I("strftime", buffer, 5, "%Y", &when); I("strftime", NULL, 5, "%Y", &when); I("strftime", buffer, 0, "%Y", &when); I("strftime", buffer, 5, NULL, &when); I("strftime", buffer, 5, "%Y", NULL); I("strftime", buffer, 5, "a", NULL); I("strftime", buffer, 1, "", &when);
	static const struct { int *field; int value; const char *format; } bad[] = {{&when.second, 61, "%S"}, {&when.second, 60, "%S"}, {&when.minute, 60, "%M"}, {&when.hour, 24, "%H"}, {&when.day, 0, "%d"}, {&when.day, 32, "%d"}, {&when.month, 12, "%m"}, {&when.year, -1, "%y"}, {&when.year, -1901, "%Y"}, {&when.year, 8100, "%Y"}, {&when.week, 7, "%a"}, {&when.day_of_year, 366, "%j"}, {&when.week, -1, "%w"}};
	for (int i = 0; i < ARRAYSIZE(bad); ++i) { const int kept = *bad[i].field; *bad[i].field = bad[i].value; note("bad %s %d\n", bad[i].format, bad[i].value); I("strftime", buffer, 20, bad[i].format, &when); *bad[i].field = kept; }
	I("wcsftime", buffer, 40, L"%Y-%m", &when); I("wcsftime", buffer, 3, L"%Y-%m", &when); I("wcsftime", NULL, 3, L"%Y", &when);
}

static void characters(void)
{
	static const unsigned char mixed[] = "\x81\x40\x82\xa0" "A\xb0\x81\x40z", lead[] = "\x81";
	static size_t length;
	const int before = (int)I("_getmbcp", 0);
	I("_setmbcp", 932); I("_getmbcp", 0);
	for (int i = 0; i < 10; ++i) { note("at %d\n", i); I("_ismbslead", mixed, mixed + i); I("_ismbstrail", mixed, mixed + i); I("_mbsbtype", mixed, i); }
	I("_ismbslead", lead, lead); I("_ismbslead", lead, lead + 1); I("_ismbstrail", lead, lead + 1); I("_ismbstrail", lead, lead); I("_ismbslead", NULL, lead); I("_ismbstrail", lead, NULL); I("_mbsbtype", NULL, 0); I("_mbsbtype", lead, 0); I("_mbsbtype", lead, 1);
	I("_mbslen", mixed); I("_mbslen", lead); I("_mbslen", NULL); I("_mbstrlen", "abc"); I("_mbsnbcnt", mixed, 2); I("_mbsnccnt", mixed, 3); I("_mbsnccnt", mixed, 4); I("_mbsnbcnt", NULL, 1); I("_mbsnextc", mixed); I("_mbsnextc", "a"); I("_mbsnextc", lead); I("_mbsnextc", NULL); I("_mbclen", mixed); I("_mbclen", "a"); I("_mbclen", lead);
	P("_mbsinc", mixed); P("_mbsinc", NULL); P("_mbsdec", mixed, mixed); P("_mbsdec", NULL, mixed); PS("\x81\x40z", "_mbsdec", buffer, buffer + 2); PS("\x81\x40z", "_mbsninc", buffer, 1); PS("\x81\x40z", "_mbsninc", buffer, 9); PS("\x81\x40zq", "_mbschr", buffer, 0x8140); PS("\x81\x40zq", "_mbschr", buffer, 0x40); PS("\x81\x40zq", "_mbschr", buffer, 0); P("_mbschr", NULL, 'a'); PS("a\x81\x40" "a", "_mbsrchr", buffer, 'a'); PS("\x81\x40zq", "_mbsrchr", buffer, 0x40);
	I("_mbscmp", mixed, "a"); I("_mbscmp", NULL, "a"); I("_mbscmp", "a", NULL); I("_mbsicmp", "aB", "Ab"); I("_mbsicmp", NULL, "a"); I("_mbsncmp", mixed, mixed, 0); I("_mbsncmp", mixed, "a", 1); I("_mbsnbcmp", mixed, "\x81", 1); I("_mbsnbicmp", "AB", "ac", 2); I("_mbsnbcmp", NULL, "a", 1); I("_mbsnicmp", "AB", "aC", 2);
	I("_mbscpy_s", buffer, 3, "\x81\x40"); I("_mbscpy_s", buffer, 2, "\x81\x40"); I("_mbscpy_s", buffer, 4, "a\x81"); I("_mbscpy_s", NULL, 4, "a"); I("_mbscpy_s", buffer, 4, NULL); I("_mbsnbcpy_s", buffer, 9, "\x81\x40z", 1); I("_mbsnbcpy_s", buffer, 9, "\x81\x40z", 2); I("_mbsnbcpy_s", buffer, 9, "\x81\x40z", 9); P("_mbsnbcpy", buffer, "\x81\x40z", 1); P("_mbsnbcpy", buffer, "\x81\x40z", 5); P("_mbsncpy", buffer, "\x81\x40z", 1); P("_mbsncpy", buffer, "\x81\x40z", 4);
	IS("a", "_mbscat_s", buffer, 4, "\x81\x40"); IS("a", "_mbscat_s", buffer, 3, "\x81\x40"); IS("a", "_mbsnbcat_s", buffer, 9, "\x81\x40z", 1); PS("a", "_mbsnbcat", buffer, "\x81\x40z", 1); PS("a", "_mbsnbcat", buffer, "\x81\x40z", 2); PS("a\x81", "_mbsnbcat", buffer, "bc", 2); PS("a\x81", "_mbscat", buffer, "bc");
	PS("aB\x82\x60", "_mbslwr", buffer); PS("aB\x82\x81", "_mbsupr", buffer); IS("aB", "_mbslwr_s", buffer, 2); IS("aB", "_mbsupr_s", buffer, 3); P("_mbslwr", NULL); PS("a\x81\x40z", "_mbsrev", buffer); PS("abc", "_mbsset", buffer, 0x8140); PS("abcd", "_mbsset", buffer, 0x8140); PS("abc", "_mbsnbset", buffer, 'z', 2); PS("abc", "_mbsnset", buffer, 'z', 2);
	PS("a \x81\x40", "_mbstok", buffer, " "); P("_mbstok", NULL, " "); PS("abc", "_mbsspnp", buffer, "ab"); I("_mbsspn", "abc", "ab"); I("_mbscspn", "abc", "c"); PS("abc", "_mbspbrk", buffer, "cb"); PS("abc", "_mbsstr", buffer, "bc"); PS("abc", "_mbsstr", buffer, ""); P("_mbsstr", NULL, "a");
	I("_ismbblead", 0x81); I("_ismbblead", 0x41); I("_ismbbtrail", 0x40); I("_ismbblead", 0x181); I("_ismbclegal", 0x8140); I("_ismbclegal", 0x817f); I("_ismbcalpha", 0x8281); I("_ismbcalpha", 'a'); I("_ismbcdigit", 0x824f); I("_ismbcdigit", '5'); I("_ismbcprint", 0x8140); I("_ismbcspace", 0x8140); I("_ismbcspace", ' '); I("_ismbcalnum", 'a'); I("_ismbbalpha", 0xb1); I("_ismbbalnum", 0xb1); I("_ismbbgraph", 0xb1); I("_ismbbprint", 0xb1); I("_ismbbpunct", 0xa1); I("_ismbbpunct", '!'); I("_ismbbkana", 0xb1); I("_ismbbkpunct", 0xa1); I("_ismbbkalnum", 0xb1);
	I("_mbctolower", 0x8260); I("_mbctolower", 'A'); I("_mbctoupper", 0x8281); I("_mbctoupper", 0x181); I("_mbbtype", 0x81, 0); I("_mbbtype", 0x40, 1); I("_mbbtype", 0x20, 1); I("_mbbtype", 0x20, 0); I("_mbbtype", 5, 0); I("_mbbtype", 0xb1, 0); I("_mbccpy_s", buffer, 1, &length, "\x81\x40"); I("_mbccpy_s", buffer, 2, &length, "\x81\x40"); N("_mbccpy", buffer, "\x81\x40"); N("_mbccpy", buffer, "\x81");
	I("_setmbcp", 12345); I("_getmbcp", 0); I("_setmbcp", 0); I("_getmbcp", 0); I("_ismbblead", 0x81); I("_setmbcp", 1361); I("_getmbcp", 0); I("_setmbcp", 65001); I("_getmbcp", 0); I("_setmbcp", -4); I("_setmbcp", before);
	P("setlocale", 99, "C"); P("setlocale", -1, "C"); P("setlocale", 0, "nowhere"); I("_configthreadlocale", 9); I("_configthreadlocale", 0); I("_configthreadlocale", 2); I("_configthreadlocale", -1); P("_create_locale", 99, "C"); P("_create_locale", 0, NULL); P("_create_locale", 0, "nowhere"); P("_wsetlocale", 99, L"C");
}

/* The words for every error, and the error each of the system's own becomes. */
static void errors(void)
{
	const char *(__cdecl *words)(int) = (void *)GetProcAddress(runtime, "strerror");
	void (__cdecl *turn)(DWORD) = (void *)GetProcAddress(runtime, "_dosmaperr");
	int before = -1;
	for (int i = 0; i < 145; ++i)
		note("%d %s\n", i, words(i));
	note("turned %d\n", turn != NULL);
	for (DWORD i = 0; turn && i < 12000; ++i) {
		*error_place() = 777;
		turn(i);
		if (*error_place() != before)
			note("from %lu: %d\n", i, before = *error_place());
	}
	*error_place() = 2;
	P("_strerror", NULL); note("%s|\n", TEXT_OF(((char *(__cdecl *)(const char *))GetProcAddress(runtime, "_strerror"))("hey")));
	note("%s|\n", TEXT_OF(((char *(__cdecl *)(const char *))GetProcAddress(runtime, "_strerror"))("")));
	note("%ls|\n", ((WCHAR *(__cdecl *)(const WCHAR *))GetProcAddress(runtime, "__wcserror"))(L"hey"));
	*error_place() = 2; N("perror", "hey"); N("_wperror", L"hey"); N("perror", NULL);
	SetLastError(5); N("_seterrormode", 0); N("_beep", 0, 0); I("_heapset", 1); I("_resetstkoflw", 0); 
}

typedef struct { void **first, **last, **end; } exit_table;
static void __cdecl counted(void) { ++fired; }
static void __cdecl simple_end(void *given) { if (given) ExitThread(3); }
static unsigned __stdcall numbered_end(void *given) { return 5; }

static void threads(void)
{
	static exit_table table;
	static unsigned id;
	UINT_PTR (__cdecl *begin)(void (__cdecl *)(void *), unsigned, void *) = (void *)GetProcAddress(runtime, "_beginthread");
	UINT_PTR (__cdecl *begin_numbered)(void *, unsigned, unsigned (__stdcall *)(void *), void *, unsigned, unsigned *) = (void *)GetProcAddress(runtime, "_beginthreadex");
	I("_beginthread", NULL, 0, NULL); I("_beginthreadex", NULL, 0, NULL, NULL, 0, NULL);
	HANDLE thread = (HANDLE)begin(simple_end, 0, (void *)1); DWORD code = 0, waited = WaitForSingleObject(thread, 2000);
	GetExitCodeThread(thread, &code); BOOL closed = CloseHandle(thread); note("ended by itself %lu %lu %d\n", waited, code, closed);
	thread = (HANDLE)begin_numbered(NULL, 0, numbered_end, NULL, 0, &id); waited = WaitForSingleObject(thread, 2000); GetExitCodeThread(thread, &code); closed = CloseHandle(thread); note("numbered %lu %lu %d %d\n", waited, code, closed, id != 0);
	I("_initialize_onexit_table", NULL); I("_initialize_onexit_table", &table); note("table %d %d\n", table.first == table.last, table.first == table.end); I("_register_onexit_function", NULL, counted); I("_register_onexit_function", &table, counted); note("table %d %d\n", (int)(table.last - table.first), (int)(table.end - table.first));
	I("_register_onexit_function", &table, NULL); note("table %d\n", (int)(table.last - table.first)); I("_register_onexit_function", &table, counted); I("_initialize_onexit_table", &table); note("table %d\n", (int)(table.last - table.first)); I("_execute_onexit_table", NULL); I("_execute_onexit_table", &table); note("table %d %d\n", table.first == table.last, table.first == table.end); I("_execute_onexit_table", &table);
	for (int i = 0; i < 40; ++i) { int (__cdecl *more)(void *, void *) = (void *)GetProcAddress(runtime, "_register_onexit_function"); if (more) more(&table, counted); }
	note("table %d %d\n", (int)(table.last - table.first), (int)(table.end - table.first)); I("_execute_onexit_table", &table);
	P("signal", 99, NULL); P("signal", 2, NULL); I("raise", 99); I("_set_error_mode", 9); I("_set_error_mode", 3); I("_set_abort_behavior", 0, 0); I("_get_pgmptr", NULL); I("_get_wpgmptr", NULL); N("_set_controlfp", 0, 0); P("_onexit", NULL); I("atexit", NULL);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	static const WCHAR *const names[] = {L"msvcrt.dll", L"ucrtbase.dll"};
	AddVectoredExceptionHandler(1, caught);
	for (int i = 0; i < ARRAYSIZE(names); ++i) {
		runtime = LoadLibraryW(names[i]);
		error_place = (void *)GetProcAddress(runtime, "_errno");
		void *(__cdecl *listen)(void *) = (void *)GetProcAddress(runtime, "_set_invalid_parameter_handler");
		/* The older runtime has no such handler. */
		older = i == 0;
		if (listen && !older) listen(refused);
		note("==== %ls\n", names[i]);
		texts(); numbers(); environment(); blocks(); files(); times(); characters(); threads(); errors();
	}
	measured_end();
}
