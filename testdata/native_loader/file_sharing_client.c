/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What one handle to a file keeps others from: every access with every sharing beside every other, then deleting, moving, copying and emptying a file
 * that is open, handles that are copies, locks on all of a file, and another process. */
#include <windows.h>
#ifndef SHOW_LINES
#include "file_sharing_answers.inc"
#endif
#include "measured_lines.h"

static WCHAR folder[MAX_PATH], path[MAX_PATH + 20], other[MAX_PATH + 20];

static HANDLE open_as(const WCHAR *name, DWORD access, DWORD share, DWORD how, DWORD flags)
{
	SetLastError(0);
	return CreateFileW(name, access, share, NULL, how, flags, NULL);
}

/* The error of a try, and nothing left open. */
static DWORD try_open(const WCHAR *name, DWORD access, DWORD share, DWORD how)
{
	const HANDLE file = open_as(name, access, share, how, 0);
	const DWORD error = GetLastError();
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	return error;
}

static void fill(const WCHAR *name)
{
	DWORD done;
	const HANDLE file = open_as(name, GENERIC_WRITE, 0, CREATE_ALWAYS, 0);
	WriteFile(file, "content", 7, &done, NULL);
	CloseHandle(file);
}

static DWORD size_of(const WCHAR *name)
{
	WIN32_FILE_ATTRIBUTE_DATA about = {0};
	return GetFileAttributesExW(name, GetFileExInfoStandard, &about) ? about.nFileSizeLow : 77;
}

static const DWORD accesses[] = {0, FILE_READ_ATTRIBUTES, FILE_WRITE_ATTRIBUTES, GENERIC_READ, GENERIC_WRITE, GENERIC_READ | GENERIC_WRITE, DELETE, FILE_READ_DATA, FILE_APPEND_DATA, GENERIC_EXECUTE, GENERIC_ALL};

static void show_pairs(void)
{
	for (int first = 0; first < (int)ARRAYSIZE(accesses); ++first)
		for (DWORD share = 0; share < 8; ++share) {
			const HANDLE file = open_as(path, accesses[first], share, OPEN_EXISTING, 0);
			note("%08lx/%lu:", accesses[first], share);
			for (int second = 0; second < (int)ARRAYSIZE(accesses); ++second) {
				note(" ");
				for (DWORD allowed = 0; allowed < 8; ++allowed)
					note("%s", try_open(path, accesses[second], allowed, OPEN_EXISTING) == ERROR_SHARING_VIOLATION ? "-" : "+");
			}
			note("\n");
			CloseHandle(file);
		}
}
