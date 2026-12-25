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

/* msvcrt's wide functions read %s as a wide string. */
#define WIDE_STRINGS 4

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
	return __stdio_common_vsprintf_s(0, buffer, size, text, NULL, list);
}

static int print_wide_checked(wchar_t *buffer, size_t size, const wchar_t *text, va_list list)
{
	return __stdio_common_vswprintf_s(WIDE_STRINGS, buffer, size, text, NULL, list);
}

static int measure_narrow(const char *text, va_list list) { return __stdio_common_vsprintf(0, NULL, 0, text, NULL, list); }
static int measure_wide(const wchar_t *text, va_list list) { return __stdio_common_vswprintf(WIDE_STRINGS, NULL, 0, text, NULL, list); }
#define ENDLESS ((size_t)-1 / sizeof(wchar_t))

OWN(int, vsnprintf)(char *buffer, size_t count, const char *text, va_list list) { return _vsnprintf(buffer, count, text, list); }
OWN(int, _vsnprintf_l)(char *buffer, size_t count, const char *text, void *locale, va_list list) { return _vsnprintf(buffer, count, text, list); }
OWN(int, _vsnprintf_c)(char *buffer, size_t count, const char *text, va_list list) { return print_narrow(buffer, count, 1, text, list); }
OWN(int, _vsnprintf_c_l)(char *buffer, size_t count, const char *text, void *locale, va_list list) { return print_narrow(buffer, count, 1, text, list); }
OWN(int, _vsnprintf_s_l)(char *buffer, size_t size, size_t count, const char *text, void *locale, va_list list)
{
	return _vsnprintf_s(buffer, size, count, text, list);
}
OWN(int, _vsprintf_l)(char *buffer, const char *text, void *locale, va_list list) { return vsprintf(buffer, text, list); }
OWN(int, _vsprintf_p)(char *buffer, size_t size, const char *text, va_list list) { return print_checked(buffer, size, text, list); }
OWN(int, _vsprintf_p_l)(char *buffer, size_t size, const char *text, void *locale, va_list list) { return print_checked(buffer, size, text, list); }
OWN(int, _vsprintf_s_l)(char *buffer, size_t size, const char *text, void *locale, va_list list) { return print_checked(buffer, size, text, list); }
OWN(int, vsprintf_s)(char *buffer, size_t size, const char *text, va_list list) { return print_checked(buffer, size, text, list); }
OWN(int, _vscprintf_l)(const char *text, void *locale, va_list list) { return measure_narrow(text, list); }
OWN(int, _vscprintf_p)(const char *text, va_list list) { return measure_narrow(text, list); }
OWN(int, _vscprintf_p_l)(const char *text, void *locale, va_list list) { return measure_narrow(text, list); }

LISTED(_snprintf_l, (char *buffer, size_t count, const char *text, void *locale, ...), locale, _vsnprintf(buffer, count, text, list))
LISTED(_snprintf_c, (char *buffer, size_t count, const char *text, ...), text, print_narrow(buffer, count, 1, text, list))
LISTED(_snprintf_c_l, (char *buffer, size_t count, const char *text, void *locale, ...), locale, print_narrow(buffer, count, 1, text, list))
LISTED(_snprintf_s, (char *buffer, size_t size, size_t count, const char *text, ...), text, _vsnprintf_s(buffer, size, count, text, list))
LISTED(_snprintf_s_l, (char *buffer, size_t size, size_t count, const char *text, void *locale, ...), locale, _vsnprintf_s(buffer, size, count, text, list))
LISTED(_sprintf_l, (char *buffer, const char *text, void *locale, ...), locale, vsprintf(buffer, text, list))
LISTED(_sprintf_p, (char *buffer, size_t size, const char *text, ...), text, print_checked(buffer, size, text, list))
LISTED(_sprintf_p_l, (char *buffer, size_t size, const char *text, void *locale, ...), locale, print_checked(buffer, size, text, list))
LISTED(_sprintf_s_l, (char *buffer, size_t size, const char *text, void *locale, ...), locale, print_checked(buffer, size, text, list))
LISTED(sprintf_s, (char *buffer, size_t size, const char *text, ...), text, print_checked(buffer, size, text, list))
LISTED(_scprintf, (const char *text, ...), text, measure_narrow(text, list))
LISTED(_scprintf_l, (const char *text, void *locale, ...), locale, measure_narrow(text, list))
LISTED(_scprintf_p, (const char *text, ...), text, measure_narrow(text, list))
LISTED(_scprintf_p_l, (const char *text, void *locale, ...), locale, measure_narrow(text, list))
