/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The objects of the shell and of COM that programs create by class: file operations, collections, jump lists, the progress window, default
 * programs, categories and the desktop's small ones, and the property values they hand around. */
#define _WIN32_WINNT 0x0a00
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <shlwapi.h>
#include <comcat.h>
#include <propidl.h>

static WCHAR folder[MAX_PATH], first[MAX_PATH], second[MAX_PATH], below[MAX_PATH];

/* There is no C library here, and the compiler calls for these. */
int memcmp(const void *left, const void *right, size_t size)
{
	const unsigned char *a = left, *b = right;
	for (; size; --size, ++a, ++b)
		if (*a != *b)
			return *a - *b;
	return 0;
}

void *memset(void *out, int value, size_t size)
{
	for (unsigned char *at = out; size; --size)
		*at++ = (unsigned char)value;
	return out;
}

void *memcpy(void *out, const void *from, size_t size)
{
	unsigned char *at = out;
	for (const unsigned char *source = from; size; --size)
		*at++ = *source++;
	return out;
}

static BOOL there(const WCHAR *path)
{
	return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL write_file(const WCHAR *path)
{
	DWORD written;
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	const BOOL done = file != INVALID_HANDLE_VALUE && WriteFile(file, "shell", 5, &written, NULL);
	CloseHandle(file);
	return done;
}

static void join(WCHAR *out, const WCHAR *base, const WCHAR *name)
{
	lstrcpyW(out, base);
	lstrcatW(out, L"\\");
	lstrcatW(out, name);
}

/* ---- classes ---- */
