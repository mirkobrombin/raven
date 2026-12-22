/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the names of files as programs and as the native API write them, and the directories a program works in. */
#include "ntdll_private.h"

typedef struct {
	UNICODE_STRING DosPath;
	HANDLE Handle;
} CURDIR;

typedef struct {
	UNICODE_STRING RelativeName;
	HANDLE ContainingDirectory;
	void *CurDirRef;
} RTL_RELATIVE_NAME;

/* The kinds of path of RtlDetermineDosPathNameType_U. */
enum { INVALID_PATH, UNC_PATH, ABSOLUTE_DRIVE_PATH, RELATIVE_DRIVE_PATH, ABSOLUTE_PATH, RELATIVE_PATH, DEVICE_PATH, UNC_DOT_PATH };

static BOOL separator(WCHAR character)
{
	return character == '\\' || character == '/';
}

NATIVE(ULONG) RtlDetermineDosPathNameType_U(const WCHAR *path)
{
	if (separator(path[0])) {
		if (!separator(path[1]))
			return ABSOLUTE_PATH;
		if (path[2] != '.' && path[2] != '?')
			return UNC_PATH;
		return separator(path[3]) ? DEVICE_PATH : path[3] ? UNC_PATH : UNC_DOT_PATH;
	}
	if (!path[0] || path[1] != ':')
		return RELATIVE_PATH;
	return separator(path[2]) ? ABSOLUTE_DRIVE_PATH : RELATIVE_DRIVE_PATH;
}

/* A device of DOS at the end of a path, with nothing but blanks or an extension after its name: the size of the name with its offset
 * above it, both in bytes, or 0. */
NATIVE(ULONG) RtlIsDosDeviceName_U(const WCHAR *path)
{
	static const WCHAR *const names[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
	const ULONG kind = RtlDetermineDosPathNameType_U(path);
	if (kind == UNC_PATH || kind == INVALID_PATH)
		return 0;
	if (kind == DEVICE_PATH)
		return CompareStringOrdinal(path, -1, L"\\\\.\\CON", -1, TRUE) == CSTR_EQUAL ? MAKELONG(3 * sizeof(WCHAR), 4 * sizeof(WCHAR)) : 0;
	const WCHAR *end = path + lstrlenW(path), *start = end;
	while (start > path && !separator(start[-1]) && !(start - 1 == path + 1 && start[-1] == ':'))
		--start;
	int length = 0;
	while (start[length] && start[length] != '.' && start[length] != ':')
		++length;
	while (length && start[length - 1] == ' ')
		--length;
	for (int index = 0; index < (int)ARRAYSIZE(names); ++index)
		if (length == lstrlenW(names[index]) && CompareStringOrdinal(start, length, names[index], length, TRUE) == CSTR_EQUAL)
			return MAKELONG(length * sizeof(WCHAR), (start - path) * sizeof(WCHAR));
	if (length == 4 && start[3] >= '1' && start[3] <= '9' &&
		(CompareStringOrdinal(start, 3, L"COM", 3, TRUE) == CSTR_EQUAL || CompareStringOrdinal(start, 3, L"LPT", 3, TRUE) == CSTR_EQUAL))
		return MAKELONG(length * sizeof(WCHAR), (start - path) * sizeof(WCHAR));
	return 0;
}

/* The sizes are in bytes, and the one answered leaves the terminator out unless the buffer was too small. */
NATIVE(ULONG) RtlGetFullPathName_U(const WCHAR *path, ULONG size, WCHAR *buffer, WCHAR **file)
{
	return GetFullPathNameW(path, size / sizeof(WCHAR), buffer, file) * sizeof(WCHAR);
}

NATIVE(NTSTATUS) RtlGetFullPathName_UEx(const WCHAR *path, ULONG size, WCHAR *buffer, WCHAR **file, ULONG *used)
{
	const ULONG count = RtlGetFullPathName_U(path, size, buffer, file);
	if (used)
		*used = count;
	return !count ? STATUS_OBJECT_NAME_INVALID : count > size ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

NATIVE(ULONG) RtlGetCurrentDirectory_U(ULONG size, WCHAR *buffer)
{
	return GetCurrentDirectoryW(size / sizeof(WCHAR), buffer) * sizeof(WCHAR);
}

NATIVE(NTSTATUS) RtlSetCurrentDirectory_U(const UNICODE_STRING *path)
{
	WCHAR *copy = copy_counted(path);
	if (!copy)
		return STATUS_NO_MEMORY;
	const NTSTATUS status = done(SetCurrentDirectoryW(copy));
	release(copy);
	return status;
}
