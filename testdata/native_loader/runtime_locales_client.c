/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The locales of the C runtime: their names, and what follows them in classes, numbers, money, dates, comparisons and bytes. */
#include <windows.h>
#include <locale.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "runtime_locales_answers.inc"
#endif

typedef struct {
	char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point, *mon_thousands_sep, *mon_grouping, *positive_sign,
		*negative_sign, numbers[8];
	WCHAR *wide[8];
} conventions;
typedef struct {
	int sec, min, hour, mday, mon, year, wday, yday, isdst;
} moment;
typedef struct {
	unsigned long value;
	unsigned short bytes, state;
} half_character;
typedef struct {
	const unsigned short *classes;
	int most;
	unsigned page;
} locale_data;
typedef struct {
	const locale_data *data;
	void *bytes;
} *runtime_locale;

/* Each call by its name in the library. */
#define CALLS(CALL) \
	CALL(char *, setlocale, (int, const char *)) CALL(WCHAR *, _wsetlocale, (int, const WCHAR *)) CALL(conventions *, localeconv, (void)) \
	CALL(int, _configthreadlocale, (int)) CALL(runtime_locale, _create_locale, (int, const char *)) CALL(void, _free_locale, (runtime_locale)) \
	CALL(runtime_locale, _get_current_locale, (void)) CALL(unsigned, ___lc_codepage_func, (void)) CALL(unsigned, ___lc_collate_cp_func, (void)) \
	CALL(int, ___mb_cur_max_func, (void)) CALL(WCHAR **, ___lc_locale_name_func, (void)) CALL(const unsigned short *, __pctype_func, (void)) \
	CALL(int, toupper, (int)) CALL(int, tolower, (int)) CALL(int, isalpha, (int)) CALL(int, isupper, (int)) CALL(int, isleadbyte, (int)) CALL(int, isprint, (int)) \
	CALL(int, ispunct, (int)) CALL(int, isspace, (int)) CALL(int, isalnum, (int)) CALL(int, iscntrl, (int)) CALL(int, isgraph, (int)) CALL(int, _isalpha_l, (int, runtime_locale)) \
	CALL(int, _toupper_l, (int, runtime_locale)) CALL(unsigned short, towupper, (unsigned short)) CALL(unsigned short, towlower, (unsigned short)) \
	CALL(int, iswalpha, (unsigned short)) CALL(int, iswupper, (unsigned short)) CALL(int, iswctype, (unsigned short, unsigned short)) \
	CALL(size_t, strftime, (char *, size_t, const char *, const moment *)) CALL(size_t, wcsftime, (WCHAR *, size_t, const WCHAR *, const moment *)) \
	CALL(size_t, _strftime_l, (char *, size_t, const char *, const moment *, runtime_locale)) \
	CALL(int, strcoll, (const char *, const char *)) CALL(int, wcscoll, (const WCHAR *, const WCHAR *)) CALL(int, _stricoll, (const char *, const char *)) \
	CALL(size_t, strxfrm, (char *, const char *, size_t)) CALL(size_t, wcsxfrm, (WCHAR *, const WCHAR *, size_t)) CALL(int, _stricmp, (const char *, const char *)) \
	CALL(int, _wcsicmp, (const WCHAR *, const WCHAR *)) CALL(int, _stricmp_l, (const char *, const char *, runtime_locale)) \
	CALL(int, mbtowc, (WCHAR *, const char *, size_t)) CALL(int, wctomb, (char *, WCHAR)) CALL(size_t, mbstowcs, (WCHAR *, const char *, size_t)) \
	CALL(size_t, wcstombs, (char *, const WCHAR *, size_t)) CALL(int, mblen, (const char *, size_t)) CALL(size_t, mbrtowc, (WCHAR *, const char *, size_t, half_character *)) \
	CALL(size_t, wcrtomb, (char *, WCHAR, half_character *)) CALL(unsigned short, btowc, (int)) CALL(int, wctob, (unsigned short)) CALL(size_t, _mbstrlen, (const char *)) \
	CALL(size_t, _mbstowcs_l, (WCHAR *, const char *, size_t, runtime_locale)) \
	CALL(double, strtod, (const char *, char **)) CALL(double, wcstod, (const WCHAR *, WCHAR **)) CALL(double, _strtod_l, (const char *, char **, runtime_locale)) \
	CALL(double, atof, (const char *)) CALL(int, __stdio_common_vsprintf, (unsigned __int64, char *, size_t, const char *, runtime_locale, va_list)) \
	CALL(int, __stdio_common_vswprintf, (unsigned __int64, WCHAR *, size_t, const WCHAR *, runtime_locale, va_list)) \
	CALL(int, __stdio_common_vsscanf, (unsigned __int64, const char *, size_t, const char *, runtime_locale, va_list)) \
	CALL(char *, _strupr, (char *)) CALL(WCHAR *, _wcsupr, (WCHAR *)) CALL(char *, _Getdays, (void)) CALL(char *, _Getmonths, (void)) CALL(WCHAR *, _W_Getdays, (void)) \
	CALL(char *, _gcvt, (double, int, char *)) CALL(int *, _errno, (void)) CALL(void, free, (void *)) CALL(char *, asctime, (const moment *)) \
	CALL(void *, _set_invalid_parameter_handler, (void *)) CALL(int, isblank, (int)) CALL(int, iswblank, (unsigned short)) CALL(int, iswprint, (unsigned short)) \
	CALL(const unsigned short *, __pwctype_func, (void)) CALL(void *, fopen, (const char *, const char *)) CALL(int, fclose, (void *)) \
	CALL(unsigned short, fputwc, (WCHAR, void *)) CALL(int, fputws, (const WCHAR *, void *)) CALL(unsigned short, fgetwc, (void *)) CALL(int, ferror, (void *)) CALL(int, fflush, (void *)) \
	CALL(unsigned short, ungetwc, (unsigned short, void *)) CALL(WCHAR *, fgetws, (WCHAR *, int, void *)) CALL(int, _setmode, (int, int)) CALL(int, _fileno, (void *)) \
	CALL(int, __stdio_common_vfwprintf, (unsigned __int64, void *, const WCHAR *, runtime_locale, va_list)) \
	CALL(int, __stdio_common_vfprintf, (unsigned __int64, void *, const char *, runtime_locale, va_list)) \
	CALL(int, __stdio_common_vswscanf, (unsigned __int64, const WCHAR *, size_t, const WCHAR *, runtime_locale, va_list))

#define DECLARE(type, name, parameters) static type(__cdecl *crt_##name) parameters;
CALLS(DECLARE)

static HMODULE library;

static void find_calls(void)
{
#define FIND(type, name, parameters) \
	if (!(crt_##name = (void *)GetProcAddress(library, #name))) \
		note("no %s\n", #name);
	CALLS(FIND)
}

static void __cdecl go_on(const WCHAR *what, const WCHAR *function, const WCHAR *file, unsigned line, uintptr_t reserved) {}

/* Letters outside ASCII are shown by their numbers. */
static void show(const char *text)
{
	if (!text) {
		note("none");
		return;
	}
	for (const char *at = text; *at; ++at) {
		if ((BYTE)*at < 32 || (BYTE)*at > 126)
			note("<%x>", (BYTE)*at);
		else
			note("%c", *at);
	}
}

static void show_wide(const WCHAR *text)
{
	if (!text) {
		note("none");
		return;
	}
	for (const WCHAR *at = text; *at; ++at) {
		if (*at < 32 || *at > 126)
			note("<%x>", *at);
		else
			note("%c", *at);
	}
}

static void names(void)
{
	static const char *const asked[] = {"", "C", "POSIX", "c", "en-US", "en_US", "EN-us", "en", "de-DE", "de", "German", "german_germany", "German_Germany.1252", "German_Austria",
		"German_Germany.850", "German_Germany.65001", "de-DE.1252", "de-DE.UTF-8", "de-DE.utf8", ".1252", ".ACP", ".OCP", ".UTF8", ".437", ".932", "Japanese", "Japanese_Japan.932", "ja-JP",
		"it-IT", "Italian_Italy.1252", "ita", "ita_ITA.1252", "american", "english-us", "usa", "us", "_USA", "enu", "English_United States.1252", "English_United Kingdom", "uk", "english",
		"chinese", "chinese-traditional", "cht", "Russian_Russia.1251", "ru-RU", "Korean_Korea.949", "xx-XX", "Klingon", "German_Nowhere", "de-US", "German_Germany.99", "German_Germany.",
		"LC_COLLATE=C;LC_CTYPE=de-DE;LC_MONETARY=C;LC_NUMERIC=it-IT;LC_TIME=C", "LC_CTYPE=de-DE", "fr-CA", "French_Canada", "ar-SA", "hi-IN", "zh-Hans", "zh-CN", "tr-TR", "x-IV", "sr-Latn-RS",
		"de-DE_phoneb"};
	for (int at = 0; at < ARRAYSIZE(asked); ++at) {
		crt_setlocale(LC_ALL, "C");
		const char *const made = crt_setlocale(LC_ALL, asked[at]);
		note("%s: ", asked[at]);
		show(made);
		if (made) {
			note(" page %u", crt____lc_codepage_func());
			note(" %u", crt____lc_collate_cp_func());
			note(" most %d", crt____mb_cur_max_func());
			WCHAR **const inner = crt____lc_locale_name_func();
			for (int category = 1; category < 6; ++category) {
				note(" ");
				show_wide(inner[category]);
			}
		}
		note("\n");
	}
	crt_setlocale(LC_ALL, "C");
	/* One category at a time. */
	static const char *const mixed[] = {"C", "de-DE", "it-IT", "en-US", "Japanese_Japan.932", "Russian_Russia.1251"};
	for (int category = 1; category < 6; ++category) {
		note("category %d: ", category);
		show(crt_setlocale(category, mixed[category]));
		note(" all ");
		show(crt_setlocale(LC_ALL, NULL));
		note(" page %u", crt____lc_codepage_func());
		note(" %u\n", crt____lc_collate_cp_func());
	}
	note("one asked: ");
	show(crt_setlocale(LC_MONETARY, NULL));
	note(" wide ");
	show_wide(crt__wsetlocale(LC_ALL, NULL));
	char whole[300];
	lstrcpynA(whole, crt_setlocale(LC_ALL, NULL), sizeof whole);
	crt_setlocale(LC_ALL, "C");
	note("\nback ");
	show(crt_setlocale(LC_ALL, whole));
	*crt__errno() = 0;
	note("\nno such category ");
	show(crt_setlocale(6, "C"));
	note(" %d ", *crt__errno());
	show(crt_setlocale(-1, "C"));
	note(" kept ");
	show(crt_setlocale(LC_ALL, NULL));
	note("\nwide ");
	show_wide(crt__wsetlocale(LC_ALL, L"German_Germany.1252"));
	crt_setlocale(LC_ALL, "C");
	note("\n");
}

static void classes(void)
{
	const unsigned short *const table = crt___pctype_func();
	for (int row = 0; row < 256; row += 32) {
		note("  %02x:", row);
		for (int at = row; at < row + 32; ++at)
			note(" %x", table[at]);
		note("\n");
	}
	note(" upper");
	for (int at = 128; at < 256; ++at)
		if (crt_toupper(at) != at)
			note(" %x", at << 8 | crt_toupper(at));
	note("\n lower");
	for (int at = 128; at < 256; ++at)
		if (crt_tolower(at) != at)
			note(" %x", at << 8 | crt_tolower(at));
	note("\n of 0xe4:");
	note(" %d", crt_isalpha(0xe4));
	note(" %d", crt_isupper(0xe4));
	note(" %d", crt_isleadbyte(0xe4));
	note(" %d", crt_isprint(0xe4));
	note(" %d", crt_ispunct(0xa7));
	note(" %d", crt_isspace(0xa0));
	note(" %d", crt_isalnum(0xb2));
	note(" %d", crt_iscntrl(0x81));
	note(" %d", crt_isgraph(0xe4));
	static const unsigned short wide[] = {'a', 'I', 'i', 0xb5, 0xdf, 0xe4, 0xff, 0x101, 0x130, 0x131, 0x3b1, 0x3c2, 0x44f, 0x5d0, 0x661, 0x1c5, 0x1e9e, 0x2170, 0x24d0, 0x3042, 0x4e00, 0xac00, 0xff41, 0xffff};
	note("\n wide");
	for (int at = 0; at < ARRAYSIZE(wide); ++at) {
		note(" %x", crt_towupper(wide[at]));
		note("/%x", crt_towlower(wide[at]));
		note("/%d", crt_iswalpha(wide[at]) != 0);
		note("%d", crt_iswupper(wide[at]) != 0);
		note("/%x", crt_iswctype(wide[at], 0x1ff));
	}
	note("\n");
}

static void money(void)
{
	const conventions *const told = crt_localeconv();
	char *const *const texts = &told->decimal_point;
	note(" texts");
	for (int at = 0; at < 10; ++at) {
		note(" |");
		show(texts[at]);
	}
	note("\n numbers");
	for (int at = 0; at < 8; ++at)
		note(" %d", told->numbers[at]);
	note("\n wide");
	for (int at = 0; at < 8; ++at) {
		note(" |");
		show_wide(told->wide[at]);
	}
	note("\n");
}

static int print(char *out, const char *format, ...)
{
	va_list list;
	va_start(list, format);
	const int size = crt___stdio_common_vsprintf(1, out, 200, format, NULL, list);
	va_end(list);
	return size;
}

static int print_wide(WCHAR *out, const WCHAR *format, ...)
{
	va_list list;
	va_start(list, format);
	const int size = crt___stdio_common_vswprintf(1, out, 200, format, NULL, list);
	va_end(list);
	return size;
}

static int scan(const char *text, const char *format, ...)
{
	va_list list;
	va_start(list, format);
	const int count = crt___stdio_common_vsscanf(0, text, (size_t)-1, format, NULL, list);
	va_end(list);
	return count;
}

static void numbers(void)
{
	char text[200], *end;
	WCHAR wide[200], *wide_end;
	double value = 0;
	int count = print(text, "%.2f %g %e %a %#.0f", 1234.5, 0.001, 12.5, 1.5, 3.0);
	note(" printed %d ", count);
	show(text);
	count = print_wide(wide, L"%.2f %g %e", 1234.5, 0.001, 12.5);
	note(" wide %d ", count);
	show_wide(wide);
	note(" read %ld", (long)(crt_strtod("3,75.5x", &end) * 100));
	note(" to %s", end);
	note(" %ld", (long)(crt_wcstod(L"3,75.5x", &wide_end) * 100));
	note(" to %ls", wide_end);
	note(" %ld", (long)(crt_atof("1.25") * 100));
	count = scan("6,25", "%lf", &value);
	note(" scanned %d", count);
	note(" %ld ", (long)(value * 100));
	crt__gcvt(2.5, 5, text);
	show(text);
	note("\n");
}

static void dates(void)
{
	static const moment when = {5, 4, 15, 17, 9, 113, 4, 289, 0}, morning = {9, 7, 3, 2, 2, 104, 2, 61, 1};
	static const char kinds[] = "aAbBcdDeFgGhHIjmMnprRStTuUVwWxXyYzZ%";
	char text[300], format[4] = "%?";
	for (int at = 0; kinds[at]; ++at) {
		format[1] = kinds[at];
		if (kinds[at] == 'z' || kinds[at] == 'Z')
			continue;
		size_t size = crt_strftime(text, sizeof text, format, &when);
		note(" %c %u ", kinds[at], (UINT)size);
		show(text);
		size = crt_strftime(text, sizeof text, format, &morning);
		note(" ");
		show(text);
	}
	static const char *const longer[] = {"%#c", "%#x", "%#d", "%#I", "%Ec", "%Ex", "%Od"};
	for (int at = 0; at < ARRAYSIZE(longer); ++at) {
		const size_t size = crt_strftime(text, sizeof text, longer[at], &when);
		note(" %s ", longer[at]);
		note("%u ", (UINT)size);
		show(size ? text : "");
	}
	WCHAR wide[300];
	crt_wcsftime(wide, ARRAYSIZE(wide), L"%c|%A|%B|%p", &when);
	note(" wide ");
	show_wide(wide);
	note("\n");
	char *const days = crt__Getdays(), *const months = crt__Getmonths();
	WCHAR *const wide_days = crt__W_Getdays();
	note(" days ");
	show(days);
	note(" months ");
	show(months);
	note(" ");
	show_wide(wide_days);
	note("\n");
	crt_free(days);
	crt_free(months);
	crt_free(wide_days);
}

static int sign(int value) { return value == 0x7fffffff ? 9 : value > 0 ? 1 : value < 0 ? -1 : 0; }

static void orders(void)
{
	static const char *const words[] = {"a", "B", "b", "A", "z", "\xe4", "\xc4", "ae", "co-op", "coop", "\xdf", "ss", ""};
	static const WCHAR *const wide[] = {L"a", L"B", L"b", L"A", L"z", L"\xe4", L"\xc4", L"ae", L"co-op", L"coop", L"\xdf", L"ss", L""};
	char key[100];
	note(" order");
	for (int at = 0; at + 1 < ARRAYSIZE(words); ++at) {
		note(" %d", sign(crt_strcoll(words[at], words[at + 1])));
		note("%d", sign(crt_wcscoll(wide[at], wide[at + 1])));
		note("%d", sign(crt__stricoll(words[at], words[at + 1])));
		note("%d", sign(crt__stricmp(words[at], words[at + 1])));
		note("%d", sign(crt__wcsicmp(wide[at], wide[at + 1])));
	}
	note(" case %d", sign(crt__stricmp("\xe4", "\xc4")));
	note("%d", sign(crt__wcsicmp(L"\xe4", L"\xc4")));
	note("%d", sign(crt__wcsicmp(L"\x44f", L"\x42f")));
	size_t size = crt_strxfrm(key, "aB", sizeof key);
	note(" key %u", (UINT)size);
	for (size_t at = 0; at < size && at < 20; ++at)
		note(" %02x", (BYTE)key[at]);
	size = crt_strxfrm(NULL, "aBc", 0);
	note(" needs %u", (UINT)size);
	WCHAR wide_key[100];
	size = crt_wcsxfrm(wide_key, L"aB", ARRAYSIZE(wide_key));
	note(" wide key %u", (UINT)size);
	for (size_t at = 0; at < size && at < 20; ++at)
		note(" %x", wide_key[at]);
	char upper[] = "stra\xdf" "e \xe4\xf6";
	WCHAR wide_upper[] = L"stra\xdf" L"e \xe4\xf6\x44f";
	note(" ");
	show(crt__strupr(upper));
	note(" ");
	show_wide(crt__wcsupr(wide_upper));
	note("\n");
}

static void bytes(void)
{
	static const char text[] = "a\x82\xa0\xe4\x80";
	WCHAR wide[20];
	char narrow[20];
	half_character state = {0};
	ZeroMemory(wide, sizeof wide);
	*crt__errno() = 0;
	size_t size = crt_mbstowcs(wide, text, 20);
	note(" whole %d", (int)size);
	note(" error %d ", *crt__errno());
	show_wide(wide);
	*crt__errno() = 0;
	note(" one");
	for (int at = 0; at < 5; ++at) {
		WCHAR one = 0x5555;
		const int taken = crt_mbtowc(&one, text + at, 5 - at);
		note(" %d", taken);
		if (taken >= 0)
			note("/%x", one);
		note("/%d", crt_mblen(text + at, 5 - at));
	}
	note(" cut %d", crt_mbtowc(wide, "\x82", 1));
	note(" error %d", *crt__errno());
	note(" step");
	for (int at = 0; at < 5; ++at) {
		WCHAR one = 0x5555;
		size = crt_mbrtowc(&one, text + at, 1, &state);
		note(" %d", (int)size);
		if ((int)size >= 0)
			note("/%x", one);
	}
	state = (half_character){0};
	static const WCHAR back[] = {'a', 0xe4, 0x20ac, 0x3042, 0x416, 0xfffd};
	note(" back");
	for (int at = 0; at < ARRAYSIZE(back); ++at) {
		ZeroMemory(narrow, sizeof narrow);
		*crt__errno() = 0;
		note(" %d", crt_wctomb(narrow, back[at]));
		note("/");
		show(narrow);
		note("/%d", *crt__errno());
		ZeroMemory(narrow, sizeof narrow);
		note("/%d", (int)crt_wcrtomb(narrow, back[at], &state));
		note("/%d", crt_wctob(back[at]));
	}
	ZeroMemory(narrow, sizeof narrow);
	note(" text %d ", (int)crt_wcstombs(narrow, L"a\xe4\x20ac", 20));
	show(narrow);
	note(" room %d", (int)crt_wcstombs(NULL, L"a\xe4\x20ac", 0));
	note(" single %x", crt_btowc(0xe4));
	note(" %x", crt_btowc(0x80));
	note(" %x", crt_btowc(0x82));
	note(" long %d\n", (int)crt__mbstrlen(text));
}

static int print_to(void *stream, const WCHAR *format, ...)
{
	va_list list;
	va_start(list, format);
	const int size = crt___stdio_common_vfwprintf(1, stream, format, NULL, list);
	va_end(list);
	return size;
}

static int print_bytes_to(void *stream, const char *format, ...)
{
	va_list list;
	va_start(list, format);
	const int size = crt___stdio_common_vfprintf(1, stream, format, NULL, list);
	va_end(list);
	return size;
}

static int scan_wide(const WCHAR *text, const WCHAR *format, ...)
{
	va_list list;
	va_start(list, format);
	const int count = crt___stdio_common_vswscanf(0, text, (size_t)-1, format, NULL, list);
	va_end(list);
	return count;
}

/* Texts of the other width, in what is printed and read, and wide characters in a stream of bytes. */
static void other_width(void)
{
	static const char some[] = "a\x82\xa0z", *const formats[] = {"[%S]", "[%ls]", "[%.2S]", "[%5S]", "[%-5.1S]"};
	static const WCHAR *const wide_formats[] = {L"[%S]", L"[%hs]", L"[%.2S]", L"[%6S]", L"[%-6.1S]"}, *const texts[] = {L"b\xe4z", L"\x3042\x3044", L"q\xd83d\xde00"};
	char text[200];
	WCHAR wide[200];
	note(" to bytes");
	for (int at = 0; at < ARRAYSIZE(formats); ++at)
		for (int which = 0; which < ARRAYSIZE(texts); ++which) {
			ZeroMemory(text, sizeof text);
			*crt__errno() = 0;
			note(" %d ", print(text, formats[at], texts[which]));
			show(text);
			note(" %d", *crt__errno());
		}
	note("\n letters");
	static const WCHAR letters[] = {'x', 0xe4, 0x3042, 0};
	for (int at = 0; at < ARRAYSIZE(letters); ++at) {
		ZeroMemory(text, sizeof text);
		*crt__errno() = 0;
		note(" %d ", print(text, "[%C|%3lc]", letters[at], letters[at]));
		show(text);
		note(" %d", *crt__errno());
	}
	note("\n to wide");
	for (int at = 0; at < ARRAYSIZE(wide_formats); ++at) {
		ZeroMemory(wide, sizeof wide);
		*crt__errno() = 0;
		note(" %d ", print_wide(wide, wide_formats[at], some));
		show_wide(wide);
		note(" %d", *crt__errno());
	}
	ZeroMemory(wide, sizeof wide);
	note(" letter %d ", print_wide(wide, L"[%C|%hc]", 0xe4, 'y'));
	show_wide(wide);
	ZeroMemory(wide, sizeof wide);
	note(" iso %d ", print_wide(wide, L"[%hs|%ls]", "\xe4", L"\xe4"));
	show_wide(wide);
	note("\n read");
	ZeroMemory(wide, sizeof wide);
	note(" %d ", scan("a\x82\xa0z q", "%S", wide));
	show_wide(wide);
	ZeroMemory(text, sizeof text);
	note(" %d ", scan_wide(L"b\xe4\x3042z q", L"%S", text));
	show(text);
	ZeroMemory(text, sizeof text);
	note(" %d ", scan("\xa0q", "%s", text));
	show(text);
	note("\n");
}

/* Wide characters in a stream, which its mode writes as they are, in the bytes of the locale, or in a form of Unicode. */
static void streams(void)
{
	static const char *const modes[] = {"wb", "wt", "wt, ccs=UTF-8", "wt, ccs=UTF-16LE", "wt, ccs=UNICODE"}, *const read_modes[] = {"rb", "rt", "rt, ccs=UTF-8", "rt, ccs=UNICODE"};
	static const WCHAR letters[] = {'x', 0xe4, 0x3042};
	char path[MAX_PATH], text[200];
	GetTempPathA(ARRAYSIZE(path), path);
	lstrcatA(path, "runtime-locales.txt");
	for (int mode = 0; mode < ARRAYSIZE(modes); ++mode) {
		void *stream = crt_fopen(path, modes[mode]);
		note(" %s", modes[mode]);
		if (!stream) {
			note(" none %d\n", *crt__errno());
			continue;
		}
		for (int at = 0; at < ARRAYSIZE(letters); ++at) {
			*crt__errno() = 0;
			note(" %x", crt_fputwc(letters[at], stream));
			note("/%d", *crt__errno());
		}
		note(" words %d", crt_fputws(L"m\x3042n\n", stream) >= 0);
		note(" format %d", print_to(stream, L"c\x3042" L"d"));
		note(" %d", print_to(stream, L"(%ls)", L"e\x3042" L"f"));
		note(" %d", print_to(stream, L"(%hs)", "i\xe4j"));
		if (mode < 2) {
			note(" %d", print_bytes_to(stream, "(%ls)", L"g\x3042h"));
			note(" %d", print_bytes_to(stream, "\x82\xa0\xe4"));
		}
		note(" error %d ", crt_ferror(stream) != 0);
		crt_fclose(stream);
		const HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
		DWORD size = 0;
		ReadFile(file, text, sizeof text, &size, NULL);
		CloseHandle(file);
		for (DWORD at = 0; at < size; ++at)
			note("%02x", (BYTE)text[at]);
		note("\n");
		for (int way = 0; way < ARRAYSIZE(read_modes); ++way) {
			if (!(stream = crt_fopen(path, read_modes[way])))
				continue;
			note("  %s", read_modes[way]);
			for (int at = 0; at < 9; ++at)
				note(" %x", crt_fgetwc(stream));
			crt_ungetwc(0x3044, stream);
			note(" again %x", crt_fgetwc(stream));
			WCHAR line[20] = L"";
			note(" line %d ", crt_fgetws(line, 20, stream) != NULL);
			show_wide(line);
			note(" error %d\n", crt_ferror(stream) != 0);
			crt_fclose(stream);
		}
	}
	/* The mode of a stream that is open already. */
	void *const stream = crt_fopen(path, "wt");
	static const int kinds[] = {0x20000, 0x40000, 0x10000, 0x8000, 0x4000, 0x4000, 5};
	note(" set");
	for (int at = 0; at < ARRAYSIZE(kinds); ++at) {
		note(" %x", crt__setmode(crt__fileno(stream), kinds[at]));
		if (at < 5)
			crt_fputws(L"\xe4\n", stream);
		crt_fflush(stream);
	}
	crt_fclose(stream);
	const HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	DWORD size = 0;
	ReadFile(file, text, sizeof text, &size, NULL);
	CloseHandle(file);
	note(" ");
	for (DWORD at = 0; at < size; ++at)
		note("%02x", (BYTE)text[at]);
	DeleteFileA(path);
	note("\n");
}

/* Numbers in hexadecimal digits with an exponent of two. */
static void powers(void)
{
	static const char *const formats[] = {"%a", "%A", "%.0a", "%.1a", "%.3a", "%#.0a", "%20a", "%-20.2a|", "%020.2a", "%+.2a", "% .20a"};
	static const double values[] = {1.5, -0.1, 0, 1.96875, 1.03125, 5e-324, 1e300};
	char text[200];
	WCHAR wide[200];
	for (int at = 0; at < ARRAYSIZE(formats); ++at) {
		note("%s", formats[at]);
		for (int which = 0; which < ARRAYSIZE(values); ++which) {
			note(" %d", print(text, formats[at], values[which]));
			note(" %s", text);
		}
		note("\n");
	}
	const unsigned __int64 infinite = 0x7ff0000000000000, none = 0x7ff8000000000000;
	note("%d ", print(text, "%a %A %010a", *(const double *)&infinite, *(const double *)&none, *(const double *)&infinite));
	note("%s ", text);
	print_wide(wide, L"%.3a", 1.5);
	show_wide(wide);
	note("\n");
}

/* Characters of UTF-8 that take four bytes, and halves of pairs. */
static void beyond(void)
{
	static const char face[] = "\xf0\x9f\x98\x80!";
	WCHAR wide[8] = {0x5555, 0x5555, 0x5555};
	char narrow[20] = "";
	half_character state = {0};
	note(" one %d", (int)crt_mbrtowc(wide, face, 5, &state));
	note("/%x", wide[0]);
	note(" older %d", crt_mbtowc(wide, face, 5));
	note("/%x", wide[0]);
	ZeroMemory(wide, sizeof wide);
	note(" whole %d ", (int)crt_mbstowcs(wide, face, 8));
	show_wide(wide);
	ZeroMemory(wide, sizeof wide);
	note(" room for one %d ", (int)crt_mbstowcs(wide, face, 1));
	show_wide(wide);
	note(" length %d", (int)crt__mbstrlen(face));
	note(" back %d ", (int)crt_wcstombs(narrow, L"\xd83d\xde00!", 20));
	show(narrow);
	ZeroMemory(narrow, sizeof narrow);
	state = (half_character){0};
	note(" halves %d", (int)crt_wcrtomb(narrow, 0xd83d, &state));
	note("/%d ", (int)crt_wcrtomb(narrow, 0xde00, &state));
	show(narrow);
	state = (half_character){0};
	note(" lone %d", (int)crt_wcrtomb(narrow, 0xde00, &state));
	note(" %d", crt_wctomb(narrow, 0xd83d));
	note(" %d\n", (int)crt_wcstombs(narrow, L"\xd83dx", 20));
}

/* What does not follow the locale: the classes of wide characters. */
static void wide_classes(void)
{
	const unsigned short *const table = crt___pwctype_func();
	for (int row = 0; row < 256; row += 32) {
		note("%02x:", row);
		for (int at = row; at < row + 32; ++at)
			note(" %x", table[at]);
		note("\n");
	}
	note("tab %x", crt_isblank('\t'));
	note(" %x", crt_isprint('\t'));
	note(" %x", crt_iswblank('\t'));
	note(" %x", crt_iswprint('\t'));
	note(" %x", crt_iswctype('\t', 0x40));
	note(" space %x", crt_iswblank(0xa0));
	note(" %x\n", crt_iswblank(0x3000));
}

/* A locale that is only passed along leaves the current one alone. */
static void passed(void)
{
	const runtime_locale german = crt__create_locale(LC_ALL, "de-DE"), none = crt__create_locale(LC_ALL, "nowhere"), numbers = crt__create_locale(LC_NUMERIC, "it-IT");
	note("made %d", german != NULL);
	note(" %d", none != NULL);
	note(" %d", numbers != NULL);
	if (german && numbers) {
		note(" page %u", german->data->page);
		note(" most %d", german->data->most);
		note(" class %x", german->data->classes[0xe4]);
		note(" other page %u", numbers->data->page);
		note(" letter %d", crt__isalpha_l(0xe4, german) != 0);
		note(" %x", crt__toupper_l(0xe4, german));
		note(" plain %x", crt_toupper(0xe4));
		note(" value %ld", (long)(crt__strtod_l("1,5", NULL, numbers) * 10));
		note(" %ld", (long)(crt__strtod_l("1,5", NULL, NULL) * 10));
		note(" order %d", sign(crt__stricmp_l("\xe4", "\xc4", german)));
		static const moment when = {5, 4, 15, 17, 9, 113, 4, 289, 0};
		char text[100];
		crt__strftime_l(text, sizeof text, "%A %x %c", &when, german);
		note(" ");
		show(text);
		WCHAR wide[10];
		note(" bytes %d", (int)crt__mbstowcs_l(wide, "\x80", 10, german));
		note(" %x", wide[0]);
		crt__free_locale(german);
		crt__free_locale(numbers);
	}
	note(" kept ");
	show(crt_setlocale(LC_ALL, NULL));
	note("\n");
}

static DWORD WINAPI other_thread(void *parameter)
{
	note(" there ");
	show(crt_setlocale(LC_ALL, NULL));
	note(" mode %d", crt__configthreadlocale(0));
	if (parameter) {
		note(" %d", crt__configthreadlocale(1));
		show(crt_setlocale(LC_ALL, "it-IT"));
	}
	return 0;
}

static void run_there(void *parameter)
{
	const HANDLE thread = CreateThread(NULL, 0, other_thread, parameter, 0, NULL);
	WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
}

static void threads(void)
{
	crt_setlocale(LC_ALL, "de-DE");
	note("threads:");
	run_there(NULL);
	run_there(&library);
	note(" here ");
	show(crt_setlocale(LC_ALL, NULL));
	note(" mode %d", crt__configthreadlocale(1));
	show(crt_setlocale(LC_ALL, "fr-FR"));
	run_there(NULL);
	note(" back %d ", crt__configthreadlocale(2));
	show(crt_setlocale(LC_ALL, NULL));
	note(" wrong %d", crt__configthreadlocale(7));
	crt_setlocale(LC_ALL, "C");
	note("\n");
}

void raven_entry(void)
{
	static const char *const tried[] = {"C", "en-US", "German_Germany.1252", "it-IT", "Japanese_Japan.932", "ru-RU", ".UTF8", "fr-FR", "tr-TR", "ar-SA"};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	library = LoadLibraryW(L"ucrtbase.dll");
	find_calls();
	/* A wrong argument is answered, where it would end the program. */
	crt__set_invalid_parameter_handler(go_on);
	names();
	for (int at = 0; at < ARRAYSIZE(tried); ++at) {
		note("in %s: ", tried[at]);
		show(crt_setlocale(LC_ALL, tried[at]));
		note("\n");
		classes();
		money();
		numbers();
		dates();
		orders();
		bytes();
		other_width();
		streams();
		beyond();
	}
	crt_setlocale(LC_ALL, "C");
	wide_classes();
	powers();
	passed();
	threads();
	measured_end();
}
