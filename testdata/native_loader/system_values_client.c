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

static void show_changes(void)
{
	const UINT old_count = gather(after);
	(void)old_count;
	for (UINT index = 0; index < ROWS && after[index].path[0]; ++index) {
		const struct row *const row = &after[index];
		UINT found = 0;
		for (; found < ROWS && before[found].path[0]; ++found)
			if (!lstrcmpA(before[found].path, row->path) && !lstrcmpA(before[found].name, row->name))
				break;
		BOOL same = found < ROWS && before[found].path[0] && before[found].size == row->size && before[found].kind == row->kind;
		for (UINT at = 0; same && at < row->size; ++at)
			same = before[found].data[at] == row->data[at];
		if (!same) {
			note(" |");
			show_value(row);
		}
	}
	CopyMemory(before, after, sizeof before);
}

static void show_block(const BYTE *block, UINT size)
{
	UINT end = size;
	while (end && block[end - 1] == 0xcc)
		--end;
	note(" wrote %d:", end);
	for (UINT index = 0; index + 4 <= ((end + 3) & ~3u) && index < 64; index += 4)
		note(" %x", *(const UINT *)(block + index));
}

static void ask(UINT action, UINT parameter, UINT first, BOOL narrow, const char *name)
{
	BYTE block[600];
	for (UINT index = 0; index < sizeof block; ++index)
		block[index] = 0xcc;
	if (first)
		*(UINT *)block = first;
	SetLastError(0xdeadbeef);
	note(narrow ? "narrow %x" : "ask %x", action);
	note(" %d", parameter);
	note(" %d", first);
	note("%s:", name);
	const BOOL done = narrow ? SystemParametersInfoA(action, parameter, block, 0) : SystemParametersInfoW(action, parameter, block, 0);
	note(" %d", done);
	note(" %d", error());
	show_block(block, sizeof block);
	note("\n");
}

/* The questions, one number each; the structures are asked with the sizes they have. */
static void questions(void)
{
	static const USHORT plain[] = {1, 3, 5, 0xa, 0xe, 0x10, 0x12, 0x16, 0x19, 0x1b, 0x23, 0x26, 0x30, 0x38, 0x44, 0x46, 0x48, 0x4a, 0x4f, 0x50, 0x53, 0x54, 0x59, 0x5c, 0x5e, 0x5f,
		0x60, 0x61, 0x62, 0x64, 0x66, 0x68, 0x6a, 0x6c, 0x6e, 0x70, 0x72, 0x73, 0x74, 0x76, 0x78, 0x7a, 0x7e, 0x80, 0x82, 0x84, 0x86, 0x88, 0x8a, 0x8c, 0x8e, 0x90, 0x92, 0x94, 0x96, 0x98};
	static const struct { USHORT action, wide, narrow; } sized[] = {{0x29, sizeof(NONCLIENTMETRICSW), sizeof(NONCLIENTMETRICSA)}, {0x29, sizeof(NONCLIENTMETRICSW) - 4, sizeof(NONCLIENTMETRICSA) - 4},
		{0x2b, sizeof(MINIMIZEDMETRICS), sizeof(MINIMIZEDMETRICS)}, {0x2d, sizeof(ICONMETRICSW), sizeof(ICONMETRICSA)}, {0x32, sizeof(FILTERKEYS), sizeof(FILTERKEYS)}, {0x34, sizeof(TOGGLEKEYS), sizeof(TOGGLEKEYS)},
		{0x36, sizeof(MOUSEKEYS), sizeof(MOUSEKEYS)}, {0x3a, sizeof(STICKYKEYS), sizeof(STICKYKEYS)}, {0x3c, sizeof(ACCESSTIMEOUT), sizeof(ACCESSTIMEOUT)}, {0x3e, sizeof(SERIALKEYSW), sizeof(SERIALKEYSA)},
		{0x40, sizeof(SOUNDSENTRYW), sizeof(SOUNDSENTRYA)}, {0x42, sizeof(HIGHCONTRASTW), sizeof(HIGHCONTRASTA)}, {0x48, sizeof(ANIMATIONINFO), sizeof(ANIMATIONINFO)}, {0x74, sizeof(AUDIODESCRIPTION), sizeof(AUDIODESCRIPTION)}};
	for (UINT index = 0; index < ARRAYSIZE(plain); ++index)
		ask(plain[index], 0, 0, FALSE, "");
	for (UINT action = 0x1000; action < 0x1070; action += 2)
		ask(action, 0, 0, FALSE, "");
	for (UINT action = 0x2000; action < 0x2030; action += 2)
		ask(action, 0, 0, FALSE, "");
	for (UINT index = 0; index < ARRAYSIZE(sized); ++index)
		for (int narrow = 0; narrow < 2; ++narrow) {
			const UINT size = narrow ? sized[index].narrow : sized[index].wide;
			for (int which = 0; which < 5; ++which)
				ask(sized[index].action, which == 3 ? 0 : which == 4 ? size + 4 : size, which == 1 ? size + 4 : which == 2 ? 0 : size, narrow, which == 1 ? " wrong" : which == 2 ? " none" : which == 3 ? " told none" : which == 4 ? " told more" : "");
		}
	ask(0x1f, sizeof(LOGFONTW), 0, FALSE, " font");
	ask(0x1f, sizeof(LOGFONTA), 0, TRUE, " font");
	ask(0x1f, 0, 0, FALSE, " font");
	ask(0x73, 10, 0, FALSE, " paper");
	ask(0x73, 200, 0, TRUE, " paper");
	ask(0x10, 0, 0, TRUE, "");
	static const USHORT bare[] = {1, 0xa, 0x10, 0x30, 0x68, 0x1000, 0x100c, 0x200e, 0x29, 0x2b, 0x9999};
	for (UINT index = 0; index < ARRAYSIZE(bare); ++index) {
		SetLastError(0xdeadbeef);
		note("nowhere %x", bare[index]);
		note(": %d", SystemParametersInfoW(bare[index], 0, NULL, 0));
		note(" %d\n", error());
	}
}

static UINT value_of(UINT action)
{
	UINT value = 0xcccccccc;
	SystemParametersInfoW(action, 0, &value, 0);
	return value;
}
