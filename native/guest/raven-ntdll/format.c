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

NATIVE_C(int) vswprintf_s(WCHAR *text, size_t room, const WCHAR *format, va_list arguments)
{
	return whole(check_wide(text, room, TRUNCATE, format, arguments), room, text, sizeof *text);
}

NATIVE_C(int) sprintf(char *text, const char *format, ...) { WITH_ARGUMENTS(vsprintf(text, format, arguments)); }
NATIVE_C(int) swprintf(WCHAR *text, const WCHAR *format, ...) { WITH_ARGUMENTS(_vswprintf(text, format, arguments)); }
NATIVE_C(int) _swprintf(WCHAR *text, const WCHAR *format, ...) { WITH_ARGUMENTS(_vswprintf(text, format, arguments)); }

NATIVE_C(int) _snprintf(char *text, size_t room, const char *format, ...)
{
	WITH_ARGUMENTS(write_narrow(OLD_TERMINATOR, text, room, format, arguments));
}

NATIVE_C(int) _snwprintf(WCHAR *text, size_t room, const WCHAR *format, ...) { WITH_ARGUMENTS(_vsnwprintf(text, room, format, arguments)); }
NATIVE_C(int) sprintf_s(char *text, size_t room, const char *format, ...) { WITH_ARGUMENTS(vsprintf_s(text, room, format, arguments)); }
NATIVE_C(int) swprintf_s(WCHAR *text, size_t room, const WCHAR *format, ...) { WITH_ARGUMENTS(vswprintf_s(text, room, format, arguments)); }

NATIVE_C(int) _snprintf_s(char *text, size_t room, size_t count, const char *format, ...)
{
	WITH_ARGUMENTS(check_narrow(text, room, count, format, arguments));
}

NATIVE_C(int) _snwprintf_s(WCHAR *text, size_t room, size_t count, const WCHAR *format, ...)
{
	WITH_ARGUMENTS(check_wide(text, room, count, format, arguments));
}

static int read_narrow(const char *text, const char *format, va_list arguments)
{
	narrow_reader reader = (narrow_reader)runtime("__stdio_common_vsscanf");
	return reader ? reader(0, text, TRUNCATE, format, NULL, arguments) : -1;
}

NATIVE_C(int) sscanf(const char *text, const char *format, ...) { WITH_ARGUMENTS(read_narrow(text, format, arguments)); }

/* A drive, a folder with its last separator, a name and an extension with its dot, each where the caller has a buffer for it. */
typedef struct {
	int drive, folder, name, extension, end;
} path_parts;

#define SPLIT(function, character) \
	static path_parts function(const character *path) \
	{ \
		path_parts parts = {0}; \
		int at = path[0] && path[1] == ':' ? 2 : 0, dot = -1; \
		parts.drive = parts.folder = parts.name = at; \
		for (; path[at]; ++at) { \
			if (path[at] == '\\' || path[at] == '/') { \
				parts.name = at + 1; \
				dot = -1; \
			} else if (path[at] == '.') { \
				dot = at; \
			} \
		} \
		parts.extension = dot < 0 ? at : dot; \
		parts.end = at; \
		return parts; \
	}

SPLIT(split_narrow, char)
SPLIT(split_wide, WCHAR)

static void copy_part(char *target, const char *path, int start, int end)
{
	if (target) {
		CopyMemory(target, path + start, end - start);
		target[end - start] = 0;
	}
}

NATIVE_C(void) _splitpath(const char *path, char *drive, char *folder, char *name, char *extension)
{
	const path_parts parts = split_narrow(path);
	copy_part(drive, path, 0, parts.drive);
	copy_part(folder, path, parts.folder, parts.name);
	copy_part(name, path, parts.name, parts.extension);
	copy_part(extension, path, parts.extension, parts.end);
}

#define INVALID_ERROR 22
#define RANGE_ERROR 34

static int fits(const void *target, size_t room, int length)
{
	return !target ? (room ? INVALID_ERROR : 0) : !room ? INVALID_ERROR : (size_t)length >= room ? RANGE_ERROR : 0;
}

#define SPLIT_CHECKED(function, split, character) \
	NATIVE_C(int) function(const character *path, character *drive, size_t drive_room, character *folder, size_t folder_room, character *name, \
		size_t name_room, character *extension, size_t extension_room) \
	{ \
		character *const targets[] = {drive, folder, name, extension}; \
		const size_t rooms[] = {drive_room, folder_room, name_room, extension_room}; \
		int error = path ? 0 : INVALID_ERROR; \
		const path_parts parts = path ? split(path) : (path_parts){0}; \
		const int starts[] = {0, parts.folder, parts.name, parts.extension, parts.end}; \
		for (int index = 0; index < 4 && !error; ++index) \
			error = fits(targets[index], rooms[index], starts[index + 1] - starts[index]); \
		for (int index = 0; index < 4; ++index) { \
			if (!targets[index] || !rooms[index]) \
				continue; \
			const int length = error ? 0 : starts[index + 1] - starts[index]; \
			CopyMemory(targets[index], path + starts[index], length * sizeof(character)); \
			targets[index][length] = 0; \
		} \
		return error; \
	}

SPLIT_CHECKED(_splitpath_s, split_narrow, char)
SPLIT_CHECKED(_wsplitpath_s, split_wide, WCHAR)

/* Puts the parts together with the colon, the separator and the dot a caller may have left out. */
#define MAKE_CHECKED(function, character) \
	NATIVE_C(int) function(character *path, size_t room, const character *drive, const character *folder, const character *name, \
		const character *extension) \
	{ \
		const character *const parts[] = {drive, folder, name, extension}; \
		size_t count = 0; \
		if (!path || !room) \
			return INVALID_ERROR; \
		for (int index = 0; index < 4; ++index) { \
			const character *part = parts[index]; \
			if (!part || !*part) \
				continue; \
			if (index == 3 && *part != '.' && count < room) \
				path[count++] = '.'; \
			for (int length = 0; *part && count < room && !(index == 0 && length); ++length) \
				path[count++] = *part++; \
			if (index == 0 && count < room) \
				path[count++] = ':'; \
			if (index == 1 && count < room && part[-1] != '\\' && part[-1] != '/') \
				path[count++] = '\\'; \
		} \
		path[count < room ? count : 0] = 0; \
		return count < room ? 0 : RANGE_ERROR; \
	}

MAKE_CHECKED(_makepath_s, char)
MAKE_CHECKED(_wmakepath_s, WCHAR)
