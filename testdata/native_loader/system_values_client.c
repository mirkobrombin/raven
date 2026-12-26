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

/* A change with everything it does: the answer, who hears of it, what is stored, and what is read afterwards. */
static void change(UINT action, UINT parameter, const void *pointer, UINT flags, UINT asks)
{
	heard[0] = 0;
	SetLastError(0xdeadbeef);
	note("set %x", action);
	note(" %d", parameter);
	note(" %x", pointer && (ULONG_PTR)pointer < 0x10000 ? (UINT)(ULONG_PTR)pointer : 0);
	note(" how %d:", flags);
	const BOOL done = SystemParametersInfoW(action, parameter, (void *)pointer, flags);
	note(" %d", done);
	note(" %d", error());
	if (asks)
		note(" now %x", value_of(asks));
	note(" heard%s", heard);
	show_changes();
	note("\n");
}

static void changes(void)
{
	/* The value is the second argument. */
	static const struct { USHORT set, get, values[3]; } by_parameter[] = {{2, 1, {0, 1, 1}}, {6, 5, {15, 1, 1}}, {0xb, 0xa, {0, 31, 40}}, {0xd, 0, {80, 75, 10}}, {0xf, 0xe, {60, 0, 900}}, {0x11, 0x10, {1, 0, 7}},
		{0x17, 0x16, {0, 3, 9}}, {0x18, 0, {90, 75, 0}}, {0x1a, 0x19, {0, 1, 2}}, {0x1c, 0x1b, {1, 0, 0}}, {0x1d, 0, {8, 4, 0}}, {0x1e, 0, {8, 4, 0}}, {0x20, 0, {700, 500, 0}},
		{0x21, 0, {1, 0, 0}}, {0x25, 0x26, {0, 1, 1}}, {0x39, 0x38, {1, 0, 0}}, {0x45, 0x44, {1, 0, 0}}, {0x47, 0x46, {1, 0, 0}}, {0x4b, 0x4a, {0, 1, 1}}, {0x51, 0x4f, {100, 0, 0}},
		{0x52, 0x50, {100, 0, 0}}, {0x55, 0x53, {1, 0, 0}}, {0x56, 0x54, {1, 0, 0}}, {0x5b, 0, {0, 0, 0}}, {0x5d, 0x5e, {3, 0, 0}}, {0x60, 0x5f, {1, 0, 0}}, {0x63, 0x62, {8, 4, 0}},
		{0x65, 0x64, {8, 4, 0}}, {0x67, 0x66, {300, 400, 0}}, {0x69, 0x68, {5, 0, 3}}, {0x6b, 0x6a, {200, 65535, 400}}, {0x6d, 0x6c, {5, 3, 3}}, {0x6f, 0x6e, {0, 1, 1}}, {0x71, 0x70, {15, 10, 25}},
		{0x77, 0x76, {1, 0, 0}}, {0x85, 0x84, {3, 0, 0}}, {0x87, 0x86, {30, 4, 0}}, {0x89, 0x88, {30, 4, 0}}, {0x8b, 0x8a, {0, 1, 1}}, {0x8d, 0x8c, {0, 1, 1}}, {0x8f, 0x8e, {0, 1, 1}}, {0x91, 0x90, {0, 1, 1}}, {0x97, 0x96, {1, 0, 0}}};
	for (UINT index = 0; index < ARRAYSIZE(by_parameter); ++index)
		for (int value = 0; value < 3; ++value)
			change(by_parameter[index].set, by_parameter[index].values[value], NULL, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE, by_parameter[index].get);
	/* The value is the third. */
	for (UINT action = 0x1001; action < 0x1056; action += 2) {
		const UINT was = value_of(action - 1);
		if (action == 0x1001 || action == 0x100f)
			continue;
		change(action, 0, (void *)(ULONG_PTR)!was, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE, action - 1);
		change(action, 0, (void *)(ULONG_PTR)(was != 0), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE, action - 1);
	}
	for (UINT action = 0x2001; action < 0x202a; action += 2) {
		const UINT was = value_of(action - 1);
		change(action, 0, (void *)(ULONG_PTR)3, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE, action - 1);
		change(action, 0, (void *)(ULONG_PTR)was, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE, action - 1);
	}
	/* How much is kept and told goes by the flags. */
	for (UINT flags = 0; flags < 8; ++flags) {
		change(0x69, 4 + flags, NULL, flags, 0x68);
		change(0x1049, 0, (void *)(ULONG_PTR)(flags & 1), flags, 0x1048);
	}
	change(0x69, 3, NULL, 3, 0x68);
	change(0x1049, 0, (void *)1, 3, 0x1048);
	const int mouse[3] = {2, 5, 1}, usual[3] = {6, 10, 1};
	change(4, 0, mouse, 3, 0);
	ask(3, 0, 0, FALSE, " changed");
	change(4, 0, usual, 3, 0);
	RECT area = {10, 20, 700, 500};
	change(0x2f, 0, &area, 3, 0);
	ask(0x30, 0, 0, FALSE, " changed");
	area.left = area.right = 5;
	change(0x2f, 0, &area, 3, 0);
	change(0x2f, 0, NULL, 3, 0);
	ask(0x30, 0, 0, FALSE, " whole");
	MINIMIZEDMETRICS small = {sizeof small, 170, 3, 4, 8};
	change(0x2c, sizeof small, &small, 3, 0);
	ask(0x2b, sizeof small, sizeof small, FALSE, " changed");
	small.iWidth = 154, small.iHorzGap = small.iVertGap = 0;
	change(0x2c, 0, &small, 3, 0);
	small.cbSize = 5;
	change(0x2c, sizeof small, &small, 3, 0);
	ICONMETRICSW icons = {sizeof icons};
	SystemParametersInfoW(0x2d, sizeof icons, &icons, 0);
	icons.iHorzSpacing = 90;
	icons.iTitleWrap = 0;
	change(0x2e, sizeof icons, &icons, 3, 0);
	icons.iHorzSpacing = 75;
	icons.iTitleWrap = 1;
	change(0x2e, sizeof icons, &icons, 3, 0);
	change(0x22, sizeof icons.lfFont, &icons.lfFont, 3, 0);
	NONCLIENTMETRICSW frame = {sizeof frame};
	SystemParametersInfoW(0x29, sizeof frame, &frame, 0);
	const NONCLIENTMETRICSW kept = frame;
	frame.iBorderWidth = 3, frame.iScrollWidth = 20, frame.iScrollHeight = 21, frame.iCaptionHeight = 30, frame.iMenuHeight = 25, frame.iPaddedBorderWidth = 2;
	change(0x2a, sizeof frame, &frame, 3, 5);
	for (int metric = 0; metric < 98; ++metric)
		if (metric != SM_SWAPBUTTON)
			note(" %d", GetSystemMetrics(metric));
	note("\n");
	frame = kept;
	change(0x2a, sizeof frame, &frame, 3, 5);
	for (int metric = 0; metric < 98; ++metric)
		note(" %d", GetSystemMetrics(metric));
	note("\n");
	FILTERKEYS filter = {sizeof filter, FKF_AVAILABLE | FKF_CLICKON, 100, 200, 300, 0};
	change(0x33, sizeof filter, &filter, 3, 0);
	TOGGLEKEYS toggle = {sizeof toggle, TKF_AVAILABLE};
	change(0x35, sizeof toggle, &toggle, 3, 0);
	MOUSEKEYS keys = {sizeof keys, MKF_AVAILABLE, 50, 2000, 3};
	change(0x37, sizeof keys, &keys, 3, 0);
	STICKYKEYS sticky = {sizeof sticky, SKF_AVAILABLE | SKF_AUDIBLEFEEDBACK};
	change(0x3b, sizeof sticky, &sticky, 3, 0);
	ACCESSTIMEOUT timeout = {sizeof timeout, ATF_ONOFFFEEDBACK, 60000};
	change(0x3d, sizeof timeout, &timeout, 3, 0);
	SOUNDSENTRYW sentry = {sizeof sentry, SSF_AVAILABLE};
	change(0x41, sizeof sentry, &sentry, 3, 0);
	ANIMATIONINFO animation = {sizeof animation, 0};
	change(0x49, sizeof animation, &animation, 3, 0);
	animation.iMinAnimate = 1;
	change(0x49, sizeof animation, &animation, 3, 0);
	change(0x14, 0, L"C:\\nowhere\\none.bmp", 3, 0);
	change(0x14, 0, L"", 3, 0);
	change(0x15, 0, L"1 2 3 4 5 6 7 8", 3, 0);
	change(0x9999, 0, NULL, 3, 0);
	/* The calls beside it that change the same values. */
	heard[0] = 0;
	note("double click %d", GetDoubleClickTime());
	note(" %d", SetDoubleClickTime(600));
	note(" %d", GetDoubleClickTime());
	note(" %d", SetDoubleClickTime(9000));
	note(" %d", GetDoubleClickTime());
	note(" %d", SetDoubleClickTime(0));
	note(" %d", GetDoubleClickTime());
	note(" swap %d", SwapMouseButton(TRUE));
	note(" %d", GetSystemMetrics(SM_SWAPBUTTON));
	note(" %d", SwapMouseButton(FALSE));
	note(" caret %d", SetCaretBlinkTime(700));
	note(" %d", GetCaretBlinkTime());
	note(" %d", SetCaretBlinkTime(530));
	note(" heard%s", heard);
	show_changes();
	note("\n");
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	WNDCLASSA kind = {0};
	kind.lpfnWndProc = procedure;
	kind.lpszClassName = "RavenValues";
	kind.hInstance = GetModuleHandleA(NULL);
	RegisterClassA(&kind);
	CreateWindowExA(0, "RavenValues", "", WS_POPUP, 0, 0, 10, 10, NULL, NULL, kind.hInstance, NULL);
	/* A profile may begin with other effects than the one that was measured. */
	SystemParametersInfoW(SPI_SETKEYBOARDCUES, 0, NULL, SPIF_UPDATEINIFILE);
	SystemParametersInfoW(SPI_SETFLATMENU, 0, (void *)1, SPIF_UPDATEINIFILE);
	SystemParametersInfoW(SPI_SETDROPSHADOW, 0, NULL, SPIF_UPDATEINIFILE);
	SystemParametersInfoW(SPI_SETFOREGROUNDLOCKTIMEOUT, 0, (void *)0x7fffffff, SPIF_UPDATEINIFILE);
	SystemParametersInfoW(SPI_SETFONTSMOOTHINGCONTRAST, 0, (void *)1200, SPIF_UPDATEINIFILE);
	gather(before);
	questions();
	changes();
	measured_end();
	return 0;
}
