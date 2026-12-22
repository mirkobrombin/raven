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

/* The native name of a file: \??\ before the full path, with a share under UNC and a path that names the device kept as it is. */
static NTSTATUS native_name(const WCHAR *path, UNICODE_STRING *result, WCHAR **file)
{
	static const WCHAR local[] = L"\\??\\", share[] = L"\\??\\UNC\\";
	WCHAR *full = NULL;
	const ULONG device = path ? RtlIsDosDeviceName_U(path) : 0;
	if (!path || !*path)
		return STATUS_OBJECT_NAME_INVALID;
	const WCHAR *rest = path, *prefix = local;
	const BOOL literal = separator(path[0]) && (separator(path[1]) || path[1] == '?') && path[2] == '?' && separator(path[3]);
	if (literal) {
		rest = path + 4;
	} else if (device) {
		rest = path + HIWORD(device) / sizeof(WCHAR);
	} else {
		const DWORD count = GetFullPathNameW(path, 0, NULL, NULL);
		if (!count)
			return last_status();
		if (!(full = allocate(((SIZE_T)count + 1) * sizeof(WCHAR))))
			return STATUS_NO_MEMORY;
		GetFullPathNameW(path, count + 1, full, NULL);
		rest = full;
		if (separator(full[0]) && separator(full[1])) {
			const BOOL dotted = full[2] == '.' && separator(full[3]);
			prefix = dotted ? local : share;
			rest = full + (dotted ? 4 : 2);
		}
	}
	const SIZE_T count = device && !literal ? LOWORD(device) / sizeof(WCHAR) : (SIZE_T)lstrlenW(rest), before = lstrlenW(prefix);
	const SIZE_T size = (before + count + 1) * sizeof(WCHAR);
	WCHAR *text = size > 0xffff ? NULL : allocate(size);
	if (text) {
		CopyMemory(text, prefix, before * sizeof(WCHAR));
		CopyMemory(text + before, rest, count * sizeof(WCHAR));
		*result = (UNICODE_STRING){(USHORT)(size - sizeof(WCHAR)), (USHORT)size, text};
		if (file) {
			WCHAR *last = text + before + count;
			while (last > text && last[-1] != '\\')
				--last;
			*file = *last ? last : NULL;
		}
	}
	release(full);
	return text ? STATUS_SUCCESS : size > 0xffff ? STATUS_NAME_TOO_LONG : STATUS_NO_MEMORY;
}

NATIVE(NTSTATUS) RtlDosPathNameToNtPathName_U_WithStatus(const WCHAR *path, UNICODE_STRING *result, WCHAR **file, CURDIR *directory)
{
	if (directory)
		ZeroMemory(directory, sizeof *directory);
	return native_name(path, result, file);
}

NATIVE(BOOLEAN) RtlDosPathNameToNtPathName_U(const WCHAR *path, UNICODE_STRING *result, WCHAR **file, CURDIR *directory)
{
	return NT_SUCCESS(RtlDosPathNameToNtPathName_U_WithStatus(path, result, file, directory));
}

/* No directory handle is kept for the current directory, so a relative name is always given whole, which is an answer too. */
NATIVE(NTSTATUS) RtlDosPathNameToRelativeNtPathName_U_WithStatus(const WCHAR *path, UNICODE_STRING *result, WCHAR **file, RTL_RELATIVE_NAME *relative)
{
	if (relative)
		ZeroMemory(relative, sizeof *relative);
	return native_name(path, result, file);
}

NATIVE(BOOLEAN) RtlDosPathNameToRelativeNtPathName_U(const WCHAR *path, UNICODE_STRING *result, WCHAR **file, RTL_RELATIVE_NAME *relative)
{
	return NT_SUCCESS(RtlDosPathNameToRelativeNtPathName_U_WithStatus(path, result, file, relative));
}

NATIVE(void) RtlReleaseRelativeName(RTL_RELATIVE_NAME *relative)
{
}

NATIVE(ULONG) RtlGetLongestNtPathLength(void)
{
	return MAX_PATH + 17;
}

NATIVE(BOOLEAN) RtlDoesFileExists_U(const WCHAR *path)
{
	return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

NATIVE(ULONG) RtlDosSearchPath_U(const WCHAR *folders, const WCHAR *name, const WCHAR *extension, ULONG size, WCHAR *buffer, WCHAR **file)
{
	return SearchPathW(folders, name, extension, size / sizeof(WCHAR), buffer, file) * sizeof(WCHAR);
}

NATIVE(NTSTATUS) RtlSetSearchPathMode(ULONG flags)
{
	return done(SetSearchPathMode(flags));
}

/* Eight characters and three after a dot, of the ones DOS allowed; blanks are told apart. */
NATIVE(BOOLEAN) RtlIsNameLegalDOS8Dot3(const UNICODE_STRING *name, ANSI_STRING *oem, BOOLEAN *spaces)
{
	const int length = name->Length / sizeof(WCHAR);
	int dot = -1;
	BOOLEAN blank = FALSE;
	char text[12];
	if (!length || length > 12)
		return FALSE;
	if (WideCharToMultiByte(CP_OEMCP, 0, name->Buffer, length, text, sizeof text, NULL, NULL) != length)
		return FALSE;
	const BOOL dots = (length == 1 && text[0] == '.') || (length == 2 && text[0] == '.' && text[1] == '.');
	for (int index = 0; !dots && index < length; ++index) {
		const BYTE character = (BYTE)text[index];
		if (character == ' ') {
			if (!index || index == length - 1 || text[index + 1] == '.')
				return FALSE;
			blank = TRUE;
		} else if (character == '.') {
			if (dot >= 0 || !index || index == length - 1 || index > 8 || length - index > 4)
				return FALSE;
			dot = index;
		} else if (character < ' ') {
			return FALSE;
		} else {
			for (const char *bad = "*?<>|\"+=,;[]:/\\"; *bad; ++bad)
				if (*bad == (char)character)
					return FALSE;
		}
	}
	if (!dots && dot < 0 && length > 8)
		return FALSE;
	if (oem) {
		oem->Length = (USHORT)min(length, oem->MaximumLength);
		for (int index = 0; index < oem->Length; ++index)
			oem->Buffer[index] = text[index] >= 'a' && text[index] <= 'z' ? text[index] - 32 : text[index];
	}
	if (spaces)
		*spaces = blank;
	return TRUE;
}
