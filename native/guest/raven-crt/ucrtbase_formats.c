/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* msvcrt.dll's own names for formatted input and output, where the Universal CRT leaves the program to call the common functions: with a
 * locale, with arguments by position, checked, and for the console. Included by ucrtbase.c. */

/* A function that takes its arguments after `last` and hands them to `call` as a list. */
#define LISTED(name, parameters, last, call) \
	OWN(int, name) parameters \
	{ \
		va_list list; \
		va_start(list, last); \
		const int result = call; \
		va_end(list); \
		return result; \
	}

/* ---- output to text ---- */

/* At most `room` characters; text that does not fit, with its end or without it as `ended` asks, gives -1. */
static int print_narrow(char *buffer, size_t room, int ended, const char *text, va_list list)
{
	const int length = _vsnprintf(buffer, room, text, list);
	if (ended && buffer && room && (length < 0 || (size_t)length >= room)) {
		buffer[room - 1] = 0;
		return -1;
	}
	return length;
}

static int print_wide(wchar_t *buffer, size_t room, int ended, const wchar_t *text, va_list list)
{
	const int length = _vsnwprintf(buffer, room, text, list);
	if (ended && buffer && room && (length < 0 || (size_t)length >= room)) {
		buffer[room - 1] = 0;
		return -1;
	}
	return length;
}

static int print_checked(char *buffer, size_t size, const char *text, va_list list)
{
	return __stdio_common_vsprintf_s(PRINT_OLDER, buffer, size, text, NULL, list);
}

static int print_wide_checked(wchar_t *buffer, size_t size, const wchar_t *text, va_list list)
{
	return __stdio_common_vswprintf_s(PRINT_OLDER_WIDE, buffer, size, text, NULL, list);
}

static int measure_narrow(const char *text, va_list list) { return __stdio_common_vsprintf(PRINT_OLDER, NULL, 0, text, NULL, list); }
static int measure_wide(const wchar_t *text, va_list list) { return __stdio_common_vswprintf(PRINT_OLDER_WIDE, NULL, 0, text, NULL, list); }
#define ENDLESS ((size_t)-1 / sizeof(wchar_t))

OWN(int, vsnprintf)(char *buffer, size_t count, const char *text, va_list list) { return _vsnprintf(buffer, count, text, list); }
OWN(int, _vsnprintf_l)(char *buffer, size_t count, const char *text, void *locale, va_list list) { return UNDER(locale, _vsnprintf(buffer, count, text, list)); }
OWN(int, _vsnprintf_c)(char *buffer, size_t count, const char *text, va_list list) { return print_narrow(buffer, count, 1, text, list); }
OWN(int, _vsnprintf_c_l)(char *buffer, size_t count, const char *text, void *locale, va_list list) { return UNDER(locale, print_narrow(buffer, count, 1, text, list)); }
OWN(int, _vsnprintf_s_l)(char *buffer, size_t size, size_t count, const char *text, void *locale, va_list list)
{
	return UNDER(locale, _vsnprintf_s(buffer, size, count, text, list));
}
OWN(int, _vsprintf_l)(char *buffer, const char *text, void *locale, va_list list) { return UNDER(locale, vsprintf(buffer, text, list)); }
OWN(int, _vsprintf_p)(char *buffer, size_t size, const char *text, va_list list) { return print_checked(buffer, size, text, list); }
OWN(int, _vsprintf_p_l)(char *buffer, size_t size, const char *text, void *locale, va_list list) { return UNDER(locale, print_checked(buffer, size, text, list)); }
OWN(int, _vsprintf_s_l)(char *buffer, size_t size, const char *text, void *locale, va_list list) { return UNDER(locale, print_checked(buffer, size, text, list)); }
OWN(int, vsprintf_s)(char *buffer, size_t size, const char *text, va_list list) { return print_checked(buffer, size, text, list); }
OWN(int, _vscprintf_l)(const char *text, void *locale, va_list list) { return UNDER(locale, measure_narrow(text, list)); }
OWN(int, _vscprintf_p)(const char *text, va_list list) { return measure_narrow(text, list); }
OWN(int, _vscprintf_p_l)(const char *text, void *locale, va_list list) { return UNDER(locale, measure_narrow(text, list)); }

LISTED(_snprintf_l, (char *buffer, size_t count, const char *text, void *locale, ...), locale, UNDER(locale, _vsnprintf(buffer, count, text, list)))
LISTED(_snprintf_c, (char *buffer, size_t count, const char *text, ...), text, print_narrow(buffer, count, 1, text, list))
LISTED(_snprintf_c_l, (char *buffer, size_t count, const char *text, void *locale, ...), locale, UNDER(locale, print_narrow(buffer, count, 1, text, list)))
LISTED(_snprintf_s, (char *buffer, size_t size, size_t count, const char *text, ...), text, _vsnprintf_s(buffer, size, count, text, list))
LISTED(_snprintf_s_l, (char *buffer, size_t size, size_t count, const char *text, void *locale, ...), locale, UNDER(locale, _vsnprintf_s(buffer, size, count, text, list)))
LISTED(_sprintf_l, (char *buffer, const char *text, void *locale, ...), locale, UNDER(locale, vsprintf(buffer, text, list)))
LISTED(_sprintf_p, (char *buffer, size_t size, const char *text, ...), text, print_checked(buffer, size, text, list))
LISTED(_sprintf_p_l, (char *buffer, size_t size, const char *text, void *locale, ...), locale, UNDER(locale, print_checked(buffer, size, text, list)))
LISTED(_sprintf_s_l, (char *buffer, size_t size, const char *text, void *locale, ...), locale, UNDER(locale, print_checked(buffer, size, text, list)))
LISTED(sprintf_s, (char *buffer, size_t size, const char *text, ...), text, print_checked(buffer, size, text, list))
LISTED(_scprintf, (const char *text, ...), text, measure_narrow(text, list))
LISTED(_scprintf_l, (const char *text, void *locale, ...), locale, UNDER(locale, measure_narrow(text, list)))
LISTED(_scprintf_p, (const char *text, ...), text, measure_narrow(text, list))
LISTED(_scprintf_p_l, (const char *text, void *locale, ...), locale, UNDER(locale, measure_narrow(text, list)))

OWN(int, vswprintf)(wchar_t *buffer, const wchar_t *text, va_list list) { return print_wide(buffer, ENDLESS, 0, text, list); }
OWN(int, _vswprintf)(wchar_t *buffer, const wchar_t *text, va_list list) { return print_wide(buffer, ENDLESS, 0, text, list); }
OWN(int, _vswprintf_l)(wchar_t *buffer, const wchar_t *text, void *locale, va_list list) { return UNDER(locale, print_wide(buffer, ENDLESS, 0, text, list)); }
OWN(int, _vsnwprintf_l)(wchar_t *buffer, size_t count, const wchar_t *text, void *locale, va_list list) { return UNDER(locale, _vsnwprintf(buffer, count, text, list)); }
OWN(int, _vsnwprintf_s_l)(wchar_t *buffer, size_t size, size_t count, const wchar_t *text, void *locale, va_list list)
{
	return UNDER(locale, _vsnwprintf_s(buffer, size, count, text, list));
}
OWN(int, _vswprintf_c)(wchar_t *buffer, size_t count, const wchar_t *text, va_list list) { return print_wide(buffer, count, 1, text, list); }
OWN(int, _vswprintf_c_l)(wchar_t *buffer, size_t count, const wchar_t *text, void *locale, va_list list)
{
	return UNDER(locale, print_wide(buffer, count, 1, text, list));
}
OWN(int, _vswprintf_p)(wchar_t *buffer, size_t size, const wchar_t *text, va_list list) { return print_wide_checked(buffer, size, text, list); }
OWN(int, _vswprintf_p_l)(wchar_t *buffer, size_t size, const wchar_t *text, void *locale, va_list list)
{
	return UNDER(locale, print_wide_checked(buffer, size, text, list));
}
OWN(int, _vswprintf_s_l)(wchar_t *buffer, size_t size, const wchar_t *text, void *locale, va_list list)
{
	return UNDER(locale, print_wide_checked(buffer, size, text, list));
}
OWN(int, vswprintf_s)(wchar_t *buffer, size_t size, const wchar_t *text, va_list list) { return print_wide_checked(buffer, size, text, list); }
OWN(int, _vscwprintf_l)(const wchar_t *text, void *locale, va_list list) { return UNDER(locale, measure_wide(text, list)); }
OWN(int, _vscwprintf_p)(const wchar_t *text, va_list list) { return measure_wide(text, list); }
OWN(int, _vscwprintf_p_l)(const wchar_t *text, void *locale, va_list list) { return UNDER(locale, measure_wide(text, list)); }

LISTED(_snwprintf_l, (wchar_t *buffer, size_t count, const wchar_t *text, void *locale, ...), locale, UNDER(locale, _vsnwprintf(buffer, count, text, list)))
LISTED(_snwprintf_s_l, (wchar_t *buffer, size_t size, size_t count, const wchar_t *text, void *locale, ...), locale,
	UNDER(locale, _vsnwprintf_s(buffer, size, count, text, list)))
LISTED(_swprintf, (wchar_t *buffer, const wchar_t *text, ...), text, print_wide(buffer, ENDLESS, 0, text, list))
LISTED(_swprintf_l, (wchar_t *buffer, const wchar_t *text, void *locale, ...), locale, UNDER(locale, print_wide(buffer, ENDLESS, 0, text, list)))
LISTED(_swprintf_c, (wchar_t *buffer, size_t count, const wchar_t *text, ...), text, print_wide(buffer, count, 1, text, list))
LISTED(_swprintf_c_l, (wchar_t *buffer, size_t count, const wchar_t *text, void *locale, ...), locale, UNDER(locale, print_wide(buffer, count, 1, text, list)))
LISTED(_swprintf_p, (wchar_t *buffer, size_t size, const wchar_t *text, ...), text, print_wide_checked(buffer, size, text, list))
LISTED(_swprintf_p_l, (wchar_t *buffer, size_t size, const wchar_t *text, void *locale, ...), locale, UNDER(locale, print_wide_checked(buffer, size, text, list)))
LISTED(_swprintf_s_l, (wchar_t *buffer, size_t size, const wchar_t *text, void *locale, ...), locale, UNDER(locale, print_wide_checked(buffer, size, text, list)))
LISTED(_scwprintf, (const wchar_t *text, ...), text, measure_wide(text, list))
LISTED(_scwprintf_l, (const wchar_t *text, void *locale, ...), locale, UNDER(locale, measure_wide(text, list)))
LISTED(_scwprintf_p, (const wchar_t *text, ...), text, measure_wide(text, list))
LISTED(_scwprintf_p_l, (const wchar_t *text, void *locale, ...), locale, UNDER(locale, measure_wide(text, list)))

/* ---- output to streams and to the console ---- */

static int print_to(void *stream, const char *text, va_list list) { return __stdio_common_vfprintf(PRINT_OLDER, stream, text, NULL, list); }
static int print_wide_to(void *stream, const wchar_t *text, va_list list) { return __stdio_common_vfwprintf(PRINT_OLDER_WIDE, stream, text, NULL, list); }
static int print_checked_to(void *stream, const char *text, va_list list) { return __stdio_common_vfprintf_s(PRINT_OLDER, stream, text, NULL, list); }
static int print_wide_checked_to(void *stream, const wchar_t *text, va_list list)
{
	return __stdio_common_vfwprintf_s(PRINT_OLDER_WIDE, stream, text, NULL, list);
}
static int print_on_console(const char *text, va_list list) { return raven_crt___conio_common_vcprintf(PRINT_OLDER, text, NULL, list); }
static int print_wide_on_console(const wchar_t *text, va_list list) { return raven_crt___conio_common_vcwprintf(PRINT_OLDER_WIDE, text, NULL, list); }
#define OUTPUT __acrt_iob_func(1)

/* The six ways of one function: to a stream or to the standard output, with arguments or a list of them, with a locale or without. */
#define STREAM_FORMS(letter, suffix, character, print) \
	OWN(int, _v##letter##printf##suffix##_l)(const character *text, void *locale, va_list list) { return UNDER(locale, print(OUTPUT, text, list)); } \
	OWN(int, _vf##letter##printf##suffix##_l)(void *stream, const character *text, void *locale, va_list list) { return UNDER(locale, print(stream, text, list)); } \
	LISTED(_##letter##printf##suffix##_l, (const character *text, void *locale, ...), locale, UNDER(locale, print(OUTPUT, text, list))) \
	LISTED(_f##letter##printf##suffix##_l, (void *stream, const character *text, void *locale, ...), locale, UNDER(locale, print(stream, text, list)))
#define PLAIN_FORMS(lead, letter, suffix, character, print) \
	OWN(int, lead##v##letter##printf##suffix)(const character *text, va_list list) { return print(OUTPUT, text, list); } \
	OWN(int, lead##vf##letter##printf##suffix)(void *stream, const character *text, va_list list) { return print(stream, text, list); } \
	LISTED(lead##letter##printf##suffix, (const character *text, ...), text, print(OUTPUT, text, list)) \
	LISTED(lead##f##letter##printf##suffix, (void *stream, const character *text, ...), text, print(stream, text, list))

STREAM_FORMS(, , char, print_to)
STREAM_FORMS(, _p, char, print_to)
STREAM_FORMS(, _s, char, print_checked_to)
STREAM_FORMS(w, , wchar_t, print_wide_to)
STREAM_FORMS(w, _p, wchar_t, print_wide_to)
STREAM_FORMS(w, _s, wchar_t, print_wide_checked_to)
PLAIN_FORMS(_, , _p, char, print_to)
PLAIN_FORMS(, , _s, char, print_checked_to)
PLAIN_FORMS(_, w, _p, wchar_t, print_wide_to)
PLAIN_FORMS(, w, _s, wchar_t, print_wide_checked_to)
OWN(int, vwprintf)(const wchar_t *text, va_list list) { return print_wide_to(OUTPUT, text, list); }

#define CONSOLE_FORMS(letter, suffix, character, print) \
	OWN(int, _vc##letter##printf##suffix)(const character *text, va_list list) { return print(text, list); } \
	OWN(int, _vc##letter##printf##suffix##_l)(const character *text, void *locale, va_list list) { return UNDER(locale, print(text, list)); } \
	LISTED(_c##letter##printf##suffix, (const character *text, ...), text, print(text, list)) \
	LISTED(_c##letter##printf##suffix##_l, (const character *text, void *locale, ...), locale, UNDER(locale, print(text, list)))

CONSOLE_FORMS(, , char, print_on_console)
CONSOLE_FORMS(, _p, char, print_on_console)
CONSOLE_FORMS(, _s, char, print_on_console)
CONSOLE_FORMS(w, , wchar_t, print_wide_on_console)
CONSOLE_FORMS(w, _p, wchar_t, print_wide_on_console)
CONSOLE_FORMS(w, _s, wchar_t, print_wide_on_console)

/* ---- input ---- */

#define INPUT __acrt_iob_func(0)
#define UNTIL_END ((size_t)-1)

/* What the last argument with a name says of the locale. */
#define LOCALE_AFTER_format NULL
#define LOCALE_AFTER_locale locale
#define TEXT_SCANS(name, wide_name, suffix, last, parameter, options) \
	LISTED(name##suffix, (const char *input, const char *format parameter, ...), last, \
		__stdio_common_vsscanf(options, input, UNTIL_END, format, LOCALE_AFTER_##last, list)) \
	LISTED(wide_name##suffix, (const wchar_t *input, const wchar_t *format parameter, ...), last, \
		__stdio_common_vswscanf(options, input, UNTIL_END, format, LOCALE_AFTER_##last, list))
#define COUNTED_SCANS(suffix, last, parameter, options) \
	LISTED(_snscanf##suffix, (const char *input, size_t count, const char *format parameter, ...), last, \
		__stdio_common_vsscanf(options, input, count, format, LOCALE_AFTER_##last, list)) \
	LISTED(_snwscanf##suffix, (const wchar_t *input, size_t count, const wchar_t *format parameter, ...), last, \
		__stdio_common_vswscanf(options, input, count, format, LOCALE_AFTER_##last, list))
#define OTHER_SCANS(lead, suffix, last, parameter, options) \
	LISTED(lead##scanf##suffix, (const char *format parameter, ...), last, __stdio_common_vfscanf(options, INPUT, format, LOCALE_AFTER_##last, list)) \
	LISTED(lead##wscanf##suffix, (const wchar_t *format parameter, ...), last, __stdio_common_vfwscanf(options, INPUT, format, LOCALE_AFTER_##last, list)) \
	LISTED(lead##fwscanf##suffix, (void *stream, const wchar_t *format parameter, ...), last, __stdio_common_vfwscanf(options, stream, format, LOCALE_AFTER_##last, list))
#define NARROW_STREAM_SCAN(name, last, parameter, options) \
	LISTED(name, (void *stream, const char *format parameter, ...), last, __stdio_common_vfscanf(options, stream, format, LOCALE_AFTER_##last, list))
#define CONSOLE_SCANS(suffix, last, parameter, options) \
	LISTED(_cscanf##suffix, (const char *format parameter, ...), last, __conio_common_vcscanf(options, format, LOCALE_AFTER_##last, list)) \
	LISTED(_cwscanf##suffix, (const wchar_t *format parameter, ...), last, __conio_common_vcwscanf(options, format, LOCALE_AFTER_##last, list))
#define NOTHING
#define A_LOCALE , void *locale

TEXT_SCANS(_sscanf, _swscanf, _l, locale, A_LOCALE, 0)
TEXT_SCANS(_sscanf, _swscanf, _s_l, locale, A_LOCALE, SCANF_SECURE)
COUNTED_SCANS(, format, NOTHING, 0)
COUNTED_SCANS(_l, locale, A_LOCALE, 0)
COUNTED_SCANS(_s, format, NOTHING, SCANF_SECURE)
COUNTED_SCANS(_s_l, locale, A_LOCALE, SCANF_SECURE)
OTHER_SCANS(, , format, NOTHING, 0)
OTHER_SCANS(, _s, format, NOTHING, SCANF_SECURE)
OTHER_SCANS(_, _l, locale, A_LOCALE, 0)
OTHER_SCANS(_, _s_l, locale, A_LOCALE, SCANF_SECURE)
NARROW_STREAM_SCAN(fscanf_s, format, NOTHING, SCANF_SECURE)
NARROW_STREAM_SCAN(_fscanf_l, locale, A_LOCALE, 0)
NARROW_STREAM_SCAN(_fscanf_s_l, locale, A_LOCALE, SCANF_SECURE)
CONSOLE_SCANS(, format, NOTHING, 0)
CONSOLE_SCANS(_l, locale, A_LOCALE, 0)
CONSOLE_SCANS(_s, format, NOTHING, SCANF_SECURE)
CONSOLE_SCANS(_s_l, locale, A_LOCALE, SCANF_SECURE)

/* ---- the bounded conversions, and numbers with a point, under a locale that is passed ---- */

UNDER_LOCALE(int, _mbstowcs_s_l, (size_t *made, wchar_t *to, size_t size, const char *text, size_t count, void *locale), mbstowcs_s(made, to, size, text, count))
UNDER_LOCALE(int, _wcstombs_s_l, (size_t *made, char *to, size_t size, const wchar_t *text, size_t count, void *locale), wcstombs_s(made, to, size, text, count))
UNDER_LOCALE(int, _strlwr_s_l, (char *text, size_t size, void *locale), _strlwr_s(text, size))
UNDER_LOCALE(int, _strupr_s_l, (char *text, size_t size, void *locale), _strupr_s(text, size))
UNDER_LOCALE(int, _wcslwr_s_l, (wchar_t *text, size_t size, void *locale), _wcslwr_s(text, size))
UNDER_LOCALE(int, _wcsupr_s_l, (wchar_t *text, size_t size, void *locale), _wcsupr_s(text, size))
UNDER_LOCALE(int, _atodbl_l, (double *out, char *text, void *locale), raven_crt__atodbl(out, text))
UNDER_LOCALE(int, _atoflt_l, (float *out, char *text, void *locale), raven_crt__atoflt(out, text))
UNDER_LOCALE(int, _atoldbl_l, (void *out, char *text, void *locale), raven_crt__atoldbl(out, text))
UNDER_LOCALE(float, _wcstof_l, (const wchar_t *text, wchar_t **end, void *locale), raven_wcstof(text, end))
UNDER_LOCALE(double, _wcstold_l, (const wchar_t *text, wchar_t **end, void *locale), raven_crt_wcstold(text, end))
