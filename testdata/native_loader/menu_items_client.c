/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What a menu item keeps of what it is made, changed and rewritten with, in every mix of masks and types, and what the calls that ask tell. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "menu_items_answers.inc"
#endif

static BOOL narrow;
static HBITMAP bitmap, other_bitmap;
static HMENU popup;
static WCHAR buffer[40];
static const WCHAR *const wide_word = L"wine", *const wide_second = L"second";

static DWORD error(void)
{
	const DWORD code = GetLastError();
	SetLastError(0xdeadbeef);
	return code == 0xdeadbeef ? 1 : code;
}

static void *word(BOOL second) { return second ? narrow ? (void *)"second" : (void *)wide_second : narrow ? (void *)"wine" : (void *)wide_word; }

static const char *what(const void *handle)
{
	const ULONG_PTR value = (ULONG_PTR)handle;
	return !value ? "none" : handle == bitmap ? "bitmap" : handle == other_bitmap ? "other" : handle == popup ? "popup" : handle == buffer ? "buffer"
		: handle == word(FALSE) ? "word" : handle == word(TRUE) ? "second" : value < 0x10000 ? "small" : "strange";
}

/* An item as a call of either width is given it. */
static MENUITEMINFOW filled(UINT mask, UINT type, void *data)
{
	const MENUITEMINFOW item = {sizeof item, mask, type, MFS_CHECKED, 777, popup, bitmap, other_bitmap, 0x4321, data, 4, bitmap};
	return item;
}

static BOOL put(HMENU menu, BOOL set, const MENUITEMINFOW *item)
{
	SetLastError(0xdeadbeef);
	if (set)
		return narrow ? SetMenuItemInfoA(menu, 0, TRUE, (const MENUITEMINFOA *)item) : SetMenuItemInfoW(menu, 0, TRUE, item);
	return narrow ? InsertMenuItemA(menu, 0, TRUE, (const MENUITEMINFOA *)item) : InsertMenuItemW(menu, 0, TRUE, item);
}

static void read(HMENU menu, UINT mask, BOOL into, UINT room)
{
	MENUITEMINFOW item;
	for (UINT index = 0; index < sizeof item; ++index)
		((BYTE *)&item)[index] = 0xcc;
	buffer[0] = narrow ? '#' : L'#';
	buffer[1] = buffer[2] = 0;
	item.cbSize = sizeof item;
	item.fMask = mask;
	item.dwTypeData = into ? buffer : NULL;
	item.cch = room;
	SetLastError(0xdeadbeef);
	const BOOL done = narrow ? GetMenuItemInfoA(menu, 0, TRUE, (MENUITEMINFOA *)&item) : GetMenuItemInfoW(menu, 0, TRUE, &item);
	note(" | %x", mask);
	if (!done) {
		note(" fails %d", error());
		return;
	}
	note(" %x", item.fType);
	note(" %x", item.fState);
	note(" %d", item.wID == (UINT)(ULONG_PTR)popup ? -7 : item.wID);
	note(" %s", what(item.hSubMenu));
	note(" %s", what(item.hbmpChecked));
	note(" %x", (void *)item.dwItemData == bitmap || (void *)item.dwItemData == other_bitmap ? 0xb17 : (void *)item.dwItemData == word(FALSE) || (void *)item.dwItemData == word(TRUE) ? 0x707 : (UINT)item.dwItemData);
	note(" %s", what(item.dwTypeData));
	note(" %d", item.cch);
	note(" %s", what(item.hbmpItem));
	note(narrow ? " [%s]" : " [%S]", buffer);
}

static void show(HMENU menu)
{
	read(menu, MIIM_TYPE, TRUE, 30);
	read(menu, MIIM_FTYPE | MIIM_STRING | MIIM_BITMAP, TRUE, 30);
	SetLastError(0xdeadbeef);
	note(" | text %d", narrow ? GetMenuStringA(menu, 0, (char *)buffer, 30, MF_BYPOSITION) : GetMenuStringW(menu, 0, buffer, 30, MF_BYPOSITION));
	note(" %d", error());
	note(" state %x\n", GetMenuState(menu, 0, MF_BYPOSITION));
}

static const UINT types[] = {MFT_STRING, MFT_BITMAP, MFT_SEPARATOR, MFT_OWNERDRAW, MFT_BITMAP | MFT_OWNERDRAW, MFT_SEPARATOR | MFT_OWNERDRAW,
	MFT_SEPARATOR | MFT_BITMAP, MFT_RADIOCHECK | MFT_RIGHTJUSTIFY, MFT_MENUBREAK | MFT_MENUBARBREAK, 0x1000 | MF_POPUP | MF_CHECKED | MF_GRAYED};
static const UINT masks[] = {MIIM_TYPE, MIIM_FTYPE, MIIM_STRING, MIIM_BITMAP, MIIM_FTYPE | MIIM_STRING, MIIM_FTYPE | MIIM_BITMAP,
	MIIM_FTYPE | MIIM_STRING | MIIM_BITMAP, MIIM_STRING | MIIM_BITMAP, MIIM_TYPE | MIIM_STRING, MIIM_TYPE | MIIM_FTYPE, MIIM_TYPE | MIIM_BITMAP,
	MIIM_TYPE | MIIM_ID | MIIM_DATA | MIIM_STATE | MIIM_CHECKMARKS, 0, 0x200};
