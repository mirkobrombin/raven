/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Parts of the shell programs take from shell32.dll: names of files and links, menus put together, pages of other programs and settings. */
#define COBJMACROS
#include <windows.h>
#include <prsht.h>
#include <shlobj.h>
#include <shlwapi.h>
#include "measured_lines.h"
#include "shell_parts_answers.inc"

static HMODULE shell;
static WCHAR folder[MAX_PATH];

static void *call(const char *name)
{
	void *found = (void *)GetProcAddress(shell, name);
	if (!found)
		note("%s is missing\n", name);
	return found;
}

/* The end of a path after the folder of the test. */
static const WCHAR *after(const WCHAR *path)
{
	const int length = lstrlenW(folder);
	return StrCmpNIW(path, folder, length) ? path : path + length;
}

static void put(const WCHAR *name)
{
	WCHAR path[MAX_PATH];
	lstrcpyW(path, folder);
	lstrcatW(path, name);
	CloseHandle(CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
}

static void take(const WCHAR *name)
{
	WCHAR path[MAX_PATH];
	lstrcpyW(path, folder);
	lstrcatW(path, name);
	SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
	if (!DeleteFileW(path))
		RemoveDirectoryW(path);
}

#ifndef SHOW_LINES
/* Newer versions of Windows only have the names, which old programs still ask for. */
static BOOL texts(void)
{
	int (WINAPI *const wide)(LPCWSTR, LPCWSTR, int) = call("StrNCmpW");
	int (WINAPI *const narrow)(LPCSTR, LPCSTR, int) = call("StrNCmpIA");
	LPWSTR (WINAPI *const copy)(LPWSTR, LPCWSTR, int) = call("StrNCpyW");
	WCHAR out[8] = L"#######";
	return wide && narrow && copy && !wide(L"abc", L"abd", 2) && wide(L"abc", L"abd", 3) < 0 && wide(L"b", L"a", 1) > 0 && !narrow("ABc", "abd", 2) &&
		narrow("ABc", "abd", 3) < 0 && copy(out, L"longer", 4) == out && !lstrcmpW(out, L"lon");
}
#endif
