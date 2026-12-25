/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the windows that tell what a file, a folder, a drive or several of them are. */
#include "items.h"
#include "commdlg.h"

enum { ID_READ_ONLY = 101, ID_HIDDEN };

typedef struct {
	WCHAR path[MAX_PATH], title[MAX_PATH + 16], names[1024], values[1536];
	DWORD attributes;
	BOOL several;
} facts;

static void add_fact(facts *what, const WCHAR *name, const WCHAR *value)
{
	const int name_length = lstrlenW(what->names), value_length = lstrlenW(what->values);
	if (name_length + lstrlenW(name) + 3 > (int)ARRAYSIZE(what->names) || value_length + lstrlenW(value) + 3 > (int)ARRAYSIZE(what->values))
		return;
	wsprintfW(what->names + name_length, L"%s\n", name);
	lstrcpyW(what->values + value_length, value);
	lstrcatW(what->values, L"\n");
}

static void add_size(facts *what, const WCHAR *name, ULONGLONG size)
{
	WCHAR text[64];
	if (StrFormatByteSizeW(size, text, ARRAYSIZE(text)))
		add_fact(what, name, text);
}

static void add_time(facts *what, const WCHAR *name, const FILETIME *time)
{
	FILETIME local;
	SYSTEMTIME moment;
	WCHAR date[80], clock[80], text[168];
	if ((!time->dwLowDateTime && !time->dwHighDateTime) || !FileTimeToLocalFileTime(time, &local) || !FileTimeToSystemTime(&local, &moment) ||
		!GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &moment, NULL, date, ARRAYSIZE(date)) ||
		!GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &moment, NULL, clock, ARRAYSIZE(clock)))
		return;
	wsprintfW(text, L"%s, %s", date, clock);
	add_fact(what, name, text);
}

/* What is below a folder; links are counted and not followed. */
static void walk(const WCHAR *folder, ULONGLONG *size, DWORD *files, DWORD *folders)
{
	WCHAR path[MAX_PATH];
	WIN32_FIND_DATAW found;
	if (lstrlenW(folder) + 3 > MAX_PATH)
		return;
	join_path(path, MAX_PATH, folder, L"*");
	const HANDLE search = FindFirstFileW(path, &found);
	if (search == INVALID_HANDLE_VALUE)
		return;
	do {
		if (!lstrcmpW(found.cFileName, L".") || !lstrcmpW(found.cFileName, L".."))
			continue;
		if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
			++*files;
			*size += (ULONGLONG)found.nFileSizeHigh << 32 | found.nFileSizeLow;
			continue;
		}
		++*folders;
		if (!(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && lstrlenW(folder) + lstrlenW(found.cFileName) + 2 < MAX_PATH) {
			join_path(path, MAX_PATH, folder, found.cFileName);
			walk(path, size, files, folders);
		}
	} while (FindNextFileW(search, &found));
	FindClose(search);
}

static void add_contents(facts *what, ULONGLONG size, DWORD files, DWORD folders)
{
	WCHAR text[64];
	add_size(what, L"Size:", size);
	wsprintfW(text, L"%u files, %u folders", files, folders);
	add_fact(what, L"Contains:", text);
}
