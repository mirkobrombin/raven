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
	/* No call but the one meant for it leaves the unit of floating point numbers set otherwise. */
	unsigned short control;
	static unsigned short control_before = 0;
	__asm__ volatile("fnstcw %0" : "=m"(control));
	if (control_before && control != control_before && lstrcmpA(name, "_controlfp_s"))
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
	IS("abc", "_strnset_s", buffer, 3, 'z', 9); I("_strnset_s", NULL, 0, 'z', 0); PS("abc", "_strrev", buffer); P("_strdup", NULL); P("_wcsdup", NULL); P("_mbsdup", NULL);
	next = NULL; PS("a,b", "strtok_s", buffer, ",", &next); P("strtok_s", NULL, ",", NULL); P("strtok_s", NULL, ",", &next); next = NULL; P("strtok_s", NULL, ",", &next); P("strtok_s", buffer, NULL, &next);
	PS("a b", "strtok", buffer, " "); P("wcstok_s", NULL, L",", NULL);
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
