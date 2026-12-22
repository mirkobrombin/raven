/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: formatted text, which the C runtime library writes and reads, and the parts of a path. */
#define _CRTIMP
#define __CRT__NO_INLINE
#include "ntdll_private.h"
#include <stdarg.h>

#define TRUNCATE ((size_t)-1)

/* The options of the runtime's formatter: _vsnprintf's missing terminator, the count of what did not fit, wide text's own meaning of %s. */
#define OLD_TERMINATOR 1
#define COUNT_ALL 2
#define OLD_WIDE 4

typedef int (__cdecl *narrow_writer)(unsigned __int64 options, char *text, size_t room, const char *format, void *locale, va_list arguments);
typedef int (__cdecl *wide_writer)(unsigned __int64 options, WCHAR *text, size_t room, const WCHAR *format, void *locale, va_list arguments);
typedef int (__cdecl *narrow_checked)(unsigned __int64 options, char *text, size_t room, size_t count, const char *format, void *locale, va_list arguments);
typedef int (__cdecl *wide_checked)(unsigned __int64 options, WCHAR *text, size_t room, size_t count, const WCHAR *format, void *locale, va_list arguments);
typedef int (__cdecl *narrow_reader)(unsigned __int64 options, const char *text, size_t room, const char *format, void *locale, va_list arguments);

/* The runtime is loaded with the first formatted text: ntdll itself is there before any other library. */
static void *runtime(const char *name)
{
	static HMODULE library;
	if (!library)
		library = LoadLibraryW(L"ucrtbase.dll");
	return library ? (void *)GetProcAddress(library, name) : NULL;
}

static int write_narrow(unsigned __int64 options, char *text, size_t room, const char *format, va_list arguments)
{
	narrow_writer writer = (narrow_writer)runtime("__stdio_common_vsprintf");
	return writer ? writer(options, text, room, format, NULL, arguments) : -1;
}

static int write_wide(unsigned __int64 options, WCHAR *text, size_t room, const WCHAR *format, va_list arguments)
{
	wide_writer writer = (wide_writer)runtime("__stdio_common_vswprintf");
	return writer ? writer(options | OLD_WIDE, text, room, format, NULL, arguments) : -1;
}

static int check_narrow(char *text, size_t room, size_t count, const char *format, va_list arguments)
{
	narrow_checked writer = (narrow_checked)runtime("__stdio_common_vsnprintf_s");
	return writer ? writer(0, text, room, count, format, NULL, arguments) : -1;
}

static int check_wide(WCHAR *text, size_t room, size_t count, const WCHAR *format, va_list arguments)
{
	wide_checked writer = (wide_checked)runtime("__stdio_common_vsnwprintf_s");
	return writer ? writer(OLD_WIDE, text, room, count, format, NULL, arguments) : -1;
}

#define WITH_ARGUMENTS(call) \
	va_list arguments; \
	va_start(arguments, format); \
	const int count_ = call; \
	va_end(arguments); \
	return count_

NATIVE_C(int) vsprintf(char *text, const char *format, va_list arguments) { return write_narrow(OLD_TERMINATOR, text, TRUNCATE, format, arguments); }
NATIVE_C(int) _vswprintf(WCHAR *text, const WCHAR *format, va_list arguments) { return write_wide(OLD_TERMINATOR, text, TRUNCATE, format, arguments); }

NATIVE_C(int) _vsnwprintf(WCHAR *text, size_t room, const WCHAR *format, va_list arguments)
{
	return write_wide(OLD_TERMINATOR, text, room, format, arguments);
}

NATIVE_C(int) _vscprintf(const char *format, va_list arguments) { return write_narrow(COUNT_ALL, NULL, 0, format, arguments); }
NATIVE_C(int) _vscwprintf(const WCHAR *format, va_list arguments) { return write_wide(COUNT_ALL, NULL, 0, format, arguments); }

NATIVE_C(int) _vsnprintf_s(char *text, size_t room, size_t count, const char *format, va_list arguments)
{
	return check_narrow(text, room, count, format, arguments);
}

NATIVE_C(int) _vsnwprintf_s(WCHAR *text, size_t room, size_t count, const WCHAR *format, va_list arguments)
{
	return check_wide(text, room, count, format, arguments);
}

/* A text that does not fit is an error here, not a shorter text. */
static int whole(int count, size_t room, void *text, size_t size)
{
	if (count >= 0 || !text || !room)
		return count;
	ZeroMemory(text, size);
	return -1;
}

NATIVE_C(int) vsprintf_s(char *text, size_t room, const char *format, va_list arguments)
{
	return whole(check_narrow(text, room, TRUNCATE, format, arguments), room, text, sizeof *text);
}
