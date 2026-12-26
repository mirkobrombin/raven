/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * SystemParametersInfo: what each question answers and writes, and what each change stores for the user, tells the windows and shows in the
 * metrics. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "system_values_answers.inc"
#endif

#define ROWS 700
static struct row { char path[60]; char name[60]; DWORD kind, size; BYTE data[600]; } before[ROWS], after[ROWS];
static char heard[2000];

static DWORD error(void)
{
	const DWORD code = GetLastError();
	SetLastError(0xdeadbeef);
	return code == 0xdeadbeef ? 1 : code;
}

static LRESULT WINAPI procedure(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if ((message == WM_SETTINGCHANGE || message == WM_DISPLAYCHANGE || message == WM_SYSCOLORCHANGE || message == WM_THEMECHANGED) && lstrlenA(heard) < 1900) {
		char text[100];
		wsprintfA(text, " <%x %x ", message, (UINT)wide);
		lstrcatA(heard, text);
		if (message == WM_SETTINGCHANGE && lengthy)
			lstrcpynA(heard + lstrlenA(heard), (const char *)lengthy, 80);
		lstrcatA(heard, ">");
		return 1;
	}
	return DefWindowProcA(window, message, wide, lengthy);
}

static UINT gather_key(HKEY parent, const char *path, struct row *rows, UINT count, int depth)
{
	HKEY key;
	if (RegOpenKeyExA(parent, path, 0, KEY_READ, &key))
		return count;
	for (DWORD index = 0; count < ROWS; ++index) {
		struct row *const row = &rows[count];
		DWORD length = sizeof row->name;
		row->size = sizeof row->data;
		const LONG code = RegEnumValueA(key, index, row->name, &length, NULL, &row->kind, row->data, &row->size);
		if (code == ERROR_NO_MORE_ITEMS)
			break;
		if (code)
			continue;
		lstrcpynA(row->path, path, sizeof row->path);
		++count;
	}
	for (DWORD index = 0; depth; ++index) {
		char inner[200], name[100];
		DWORD length = sizeof name;
		if (RegEnumKeyExA(key, index, name, &length, NULL, NULL, NULL, NULL))
			break;
		wsprintfA(inner, "%s\\%s", path, name);
		count = gather_key(parent, inner, rows, count, depth - 1);
	}
	RegCloseKey(key);
	return count;
}

static UINT gather(struct row *rows)
{
	for (UINT index = 0; index < ROWS; ++index)
		rows[index].path[0] = 0;
	return gather_key(HKEY_CURRENT_USER, "Control Panel", rows, 0, 3);
}

static void show_value(const struct row *row)
{
	note(" %s", row->path + 14);
	note("\\%s", row->name);
	note(" %d:", row->kind);
	if (row->kind == REG_SZ)
		note(" '%s'", row->data);
	else
		for (UINT index = 0; index < row->size && index < 100; ++index)
			note("%02x", row->data[index]);
}
