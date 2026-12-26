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

static void inserted(void)
{
	for (int mask = 0; mask < (int)ARRAYSIZE(masks); ++mask)
		for (int type = 0; type < (int)ARRAYSIZE(types); ++type)
			for (int data = 0; data < 2; ++data) {
				const HMENU menu = CreatePopupMenu();
				const MENUITEMINFOW item = filled(masks[mask], types[type], data ? NULL : masks[mask] & MIIM_TYPE && types[type] & MFT_BITMAP ? (void *)bitmap : word(FALSE));
				note("insert %x", masks[mask]);
				note(" %x", types[type]);
				note(" %s", what(item.dwTypeData));
				const BOOL done = put(menu, FALSE, &item);
				note(": %d", done);
				note(" %d", error());
				note(" of %d", GetMenuItemCount(menu));
				if (done)
					show(menu);
				else
					note("\n");
				DestroyMenu(menu);
			}
}

/* The item that changes begin from: text, a bitmap, a separator, one the program draws, or text with a bitmap. */
static HMENU begun(int kind)
{
	const HMENU menu = CreatePopupMenu();
	MENUITEMINFOW item = filled(MIIM_TYPE | MIIM_ID | MIIM_DATA, MFT_STRING, word(FALSE));
	switch (kind) {
	case 1: item.fType = MFT_BITMAP; item.dwTypeData = (WCHAR *)bitmap; break;
	case 2: item.fType = MFT_SEPARATOR; break;
	case 3: item.fMask = MIIM_FTYPE | MIIM_STRING; item.fType = MFT_OWNERDRAW; break;
	case 4: item.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_BITMAP | MIIM_STATE; break;
	}
	put(menu, FALSE, &item);
	return menu;
}

static void changed(void)
{
	for (int kind = 0; kind < 5; ++kind)
		for (int mask = 0; mask < (int)ARRAYSIZE(masks); ++mask)
			for (int type = 0; type < 6; ++type)
				for (int data = 0; data < 2; ++data) {
					const HMENU menu = begun(kind);
					MENUITEMINFOW item = filled(masks[mask], types[type], data ? NULL : masks[mask] & MIIM_TYPE && types[type] & MFT_BITMAP ? (void *)other_bitmap : word(TRUE));
					item.hbmpItem = other_bitmap;
					item.dwItemData = 0x8765;
					note("change %d", kind);
					note(" %x", masks[mask]);
					note(" %x", types[type]);
					note(" %s", what(item.dwTypeData));
					note(": %d", put(menu, TRUE, &item));
					note(" %d", error());
					show(menu);
					DestroyMenu(menu);
				}
}

static void rewritten(void)
{
	static const UINT flags[] = {MF_STRING, MF_BITMAP, MF_SEPARATOR, MF_OWNERDRAW, MF_BITMAP | MF_OWNERDRAW, MF_SEPARATOR | MF_BITMAP, MF_GRAYED | MF_CHECKED, MF_DISABLED | MF_HILITE,
		MF_MENUBREAK, MF_MENUBARBREAK | MF_HELP, MF_POPUP, MF_POPUP | MF_BITMAP, MF_DEFAULT, MF_USECHECKBITMAPS};
	for (int kind = 0; kind < 6; ++kind)
		for (int index = 0; index < (int)ARRAYSIZE(flags); ++index)
			for (int data = 0; data < 2; ++data) {
				const HMENU menu = kind == 5 ? CreatePopupMenu() : begun(kind);
				const HMENU inner = CreatePopupMenu(), kept = popup;
				const void *const given = data ? NULL : flags[index] & MF_BITMAP ? (void *)other_bitmap : word(TRUE);
				const UINT_PTR id = flags[index] & MF_POPUP ? (UINT_PTR)inner : 0x12345;
				BOOL done;
				if (flags[index] & MF_POPUP)
					popup = inner;
				SetLastError(0xdeadbeef);
				if (kind == 5)
					done = narrow ? AppendMenuA(menu, flags[index], id, given) : AppendMenuW(menu, flags[index], id, given);
				else
					done = narrow ? ModifyMenuA(menu, 0, flags[index] | MF_BYPOSITION, id, given) : ModifyMenuW(menu, 0, flags[index] | MF_BYPOSITION, id, given);
				note(kind == 5 ? "append" : "rewrite %d", kind);
				note(" %x", flags[index]);
				note(" %s", what(given));
				note(": %d", done);
				note(" %d", error());
				if (GetMenuItemCount(menu)) {
					read(menu, MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_CHECKMARKS | MIIM_DATA, FALSE, 0);
					show(menu);
				} else
					note("\n");
				DestroyMenu(menu);
				if (IsMenu(inner))
					DestroyMenu(inner);
				popup = kept;
			}
}

/* Rooms too small, sizes of the structure, the numbers that stand for a system's bitmap, and state bits. */
static void edges(void)
{
	HMENU menu = begun(0);
	for (UINT room = 0; room < 7; ++room) {
		note("room %d", room);
		read(menu, MIIM_TYPE, TRUE, room);
		read(menu, MIIM_STRING, TRUE, room);
		read(menu, MIIM_STRING, FALSE, room);
		buffer[0] = narrow ? '#' : L'#';
		buffer[1] = 0;
		note(" | %d", narrow ? GetMenuStringA(menu, 0, (char *)buffer, room, MF_BYPOSITION) : GetMenuStringW(menu, 0, buffer, room, MF_BYPOSITION));
		note(narrow ? " [%s]\n" : " [%S]\n", buffer);
	}
	for (int size = sizeof(MENUITEMINFOW) + 8; size >= (int)sizeof(MENUITEMINFOW) - 48; size -= 4) {
		MENUITEMINFOW item = filled(MIIM_TYPE, MFT_STRING, word(TRUE));
		item.cbSize = size;
		note("size %d less", (int)sizeof(MENUITEMINFOW) - size);
		note(" insert %d", put(menu, FALSE, &item));
		note(" %d", error());
		note(" set %d", put(menu, TRUE, &item));
		note(" %d", error());
		item.dwTypeData = buffer;
		SetLastError(0xdeadbeef);
		note(" get %d", narrow ? GetMenuItemInfoA(menu, 0, TRUE, (MENUITEMINFOA *)&item) : GetMenuItemInfoW(menu, 0, TRUE, &item));
		note(" %d\n", error());
	}
	DestroyMenu(menu);
	for (int number = -1; number < 14; ++number) {
		menu = CreatePopupMenu();
		MENUITEMINFOW item = filled(MIIM_BITMAP | MIIM_ID, 0, NULL);
		item.hbmpItem = (HBITMAP)(INT_PTR)number;
		note("system's %d", number);
		note(": %d", put(menu, FALSE, &item));
		note(" %d", error());
		item.hbmpItem = NULL;
		item.fMask = MIIM_BITMAP | MIIM_FTYPE;
		GetMenuItemInfoW(menu, 0, TRUE, &item);
		note(" %d", (int)(INT_PTR)item.hbmpItem);
		note(" %x", item.fType);
		item.fMask = MIIM_TYPE;
		GetMenuItemInfoW(menu, 0, TRUE, &item);
		note(" %x", item.fType);
		note(" %d\n", (int)(INT_PTR)item.dwTypeData);
		DestroyMenu(menu);
	}
	for (int bit = 0; bit < 32; ++bit) {
		menu = CreatePopupMenu();
		MENUITEMINFOW item = filled(MIIM_STATE | MIIM_FTYPE, 0, NULL);
		item.fState = 1u << bit;
		note("bit %x", 1u << bit);
		note(": state %d", put(menu, FALSE, &item));
		note(" %d", error());
		read(menu, MIIM_STATE, FALSE, 0);
		item.fState = 0;
		item.fType = 1u << bit;
		note(" type %d", put(menu, FALSE, &item));
		note(" %d", error());
		read(menu, MIIM_FTYPE, FALSE, 0);
		note("\n");
		DestroyMenu(menu);
	}
}

/* Which item a number names, with menus inside menus, and what the calls on one item answer. */
static void named(void)
{
	const HMENU menu = CreateMenu(), first = CreatePopupMenu(), second = CreatePopupMenu(), spare = CreatePopupMenu();
	AppendMenuW(first, MF_STRING, 10, L"ten");
	AppendMenuW(first, MF_STRING | MF_GRAYED, 11, L"eleven");
	AppendMenuW(first, MF_SEPARATOR, 0, NULL);
	AppendMenuW(second, MF_STRING, 10, L"ten again");
	AppendMenuW(second, MF_STRING, 21, L"twenty one");
	AppendMenuW(menu, MF_POPUP, (UINT_PTR)first, L"first");
	AppendMenuW(menu, MF_POPUP, (UINT_PTR)second, L"second");
	AppendMenuW(menu, MF_STRING, 21, L"outer");
	MENUITEMINFOW item = {sizeof item, MIIM_ID};
	item.wID = 11;
	SetMenuItemInfoW(menu, 1, TRUE, &item);
	for (int which = -1; which < 26; which = which == 4 ? 10 : which == 11 ? 21 : which + 1)
		for (int position = 0; position < 2; ++position) {
			const UINT how = position ? MF_BYPOSITION : MF_BYCOMMAND;
			WCHAR text[30] = L"-";
			note("item %d %d:", which, position);
			SetLastError(0xdeadbeef);
			note(" state %x", GetMenuState(menu, which, how));
			note(" %d", error());
			note(" text %d", GetMenuStringW(menu, which, text, 30, how));
			note(" %d", error());
			note(" [%S]", text);
			note(" long %d", GetMenuStringW(menu, which, NULL, 0, how));
			note(" id %d", GetMenuItemID(menu, which));
			note(" %d", error());
			note(" sub %d", GetSubMenu(menu, which) != NULL);
			note(" %d", error());
			note(" enable %x", EnableMenuItem(menu, which, how | MF_GRAYED));
			note(" %d", error());
			note(" %x", EnableMenuItem(menu, which, how | MF_ENABLED));
			note(" check %x", CheckMenuItem(menu, which, how | MF_CHECKED));
			note(" %d", error());
			note(" %x", CheckMenuItem(menu, which, how));
			note(" default %d", SetMenuDefaultItem(menu, which, position));
			note(" %d", error());
			note(" is %d", GetMenuDefaultItem(menu, FALSE, 0) == (UINT)(ULONG_PTR)first ? -7 : (int)GetMenuDefaultItem(menu, FALSE, 0));
			note(" %d", GetMenuDefaultItem(menu, TRUE, 0));
			note(" %d\n", error());
		}
	note("no menu: state %x", GetMenuState(NULL, 0, 0));
	note(" %d", error());
	note(" count %d", GetMenuItemCount(NULL));
	note(" %d", error());
	note(" id %d", GetMenuItemID(NULL, 0));
	note(" %d", error());
	note(" sub %d", GetSubMenu(NULL, 0) != NULL);
	note(" %d", error());
	note(" default %d", GetMenuDefaultItem(NULL, 0, 0));
	note(" %d", error());
	note(" append %d", AppendMenuW(NULL, 0, 0, L"a"));
	note(" %d", error());
	note(" append a menu that isn't %d", AppendMenuW(menu, MF_POPUP, 0x1234, L"a"));
	note(" %d", error());
	note(" text %d", GetMenuStringW(NULL, 0, buffer, 3, 0));
	note(" %d", error());
	note(" enable %x", EnableMenuItem(NULL, 0, 0));
	note(" %d", error());
	note(" check %x", CheckMenuItem(NULL, 0, 0));
	note(" %d", error());
	note(" remove %d", RemoveMenu(NULL, 0, 0));
	note(" %d", error());
	note(" destroy %d", DestroyMenu(NULL));
	note(" %d\n", error());
	note("remove %d", RemoveMenu(menu, 99, MF_BYCOMMAND));
	note(" %d", error());
	note(" %d", RemoveMenu(menu, 9, MF_BYPOSITION));
	note(" %d", error());
	note(" inner %d", RemoveMenu(menu, 10, MF_BYCOMMAND));
	note(" %d", error());
	note(" left %d", GetMenuItemCount(first));
	note(" %d", GetMenuItemCount(second));
	note(" popup %d", RemoveMenu(menu, 0, MF_BYPOSITION));
	note(" lives %d", IsMenu(first));
	note(" delete %d", DeleteMenu(menu, 0, MF_BYPOSITION));
	note(" lives %d\n", IsMenu(second));
	item.fMask = MIIM_SUBMENU;
	item.hSubMenu = spare;
	AppendMenuW(menu, MF_STRING, 5, L"five");
	note("give a menu %d", SetMenuItemInfoW(menu, 0, TRUE, &item));
	note(" %d", error());
	note(" id %d", GetMenuItemID(menu, 0));
	item.hSubMenu = (HMENU)0x1234;
	note(" one that isn't %d", SetMenuItemInfoW(menu, 0, TRUE, &item));
	note(" %d", error());
	item.hSubMenu = menu;
	note(" itself %d", SetMenuItemInfoW(menu, 0, TRUE, &item));
	note(" %d", error());
	item.hSubMenu = NULL;
	note(" none %d", SetMenuItemInfoW(menu, 0, TRUE, &item));
	note(" lives %d\n", IsMenu(spare));
	DestroyMenu(menu);
	DestroyMenu(first);
}

/* What becomes of a submenu whose item changes, and of a menu that hangs from another and goes. */
static void hanging(void)
{
	const HMENU menu = CreateMenu(), inner = CreatePopupMenu(), next = CreatePopupMenu(), third = CreatePopupMenu();
	AppendMenuW(menu, MF_POPUP, (UINT_PTR)inner, L"one");
	AppendMenuW(menu, MF_POPUP, (UINT_PTR)third, L"three");
	AppendMenuW(menu, MF_POPUP, (UINT_PTR)third, L"three again");
	note("renamed %d", ModifyMenuW(menu, 0, MF_BYPOSITION | MF_STRING, 55, L"two"));
	note(" same %d", GetSubMenu(menu, 0) == inner);
	note(" id %d", GetMenuItemID(menu, 0));
	note(" lives %d", IsMenu(inner));
	note(" replaced %d", ModifyMenuW(menu, 0, MF_BYPOSITION | MF_POPUP, (UINT_PTR)next, L"three"));
	note(" lives %d", IsMenu(inner));
	note(" %d", GetSubMenu(menu, 0) == next);
	note(" destroyed %d", DestroyMenu(next));
	note(" still there %d", GetSubMenu(menu, 0) != NULL);
	note(" state %x", GetMenuState(menu, 0, MF_BYPOSITION));
	note(" count %d", GetMenuItemCount(menu));
	note(" twice %d", GetSubMenu(menu, 1) == GetSubMenu(menu, 2));
	note(" deleted %d", DeleteMenu(menu, 1, MF_BYPOSITION));
	note(" lives %d", IsMenu(third));
	note(" %d", GetSubMenu(menu, 1) != NULL);
	note(" gone %d", DestroyMenu(menu));
	note(" %d\n", IsMenu(third));
	const HMENU empty = CreatePopupMenu();
	note("empty text: %d", AppendMenuW(empty, MF_STRING, 9, L""));
	SetLastError(0xdeadbeef);
	narrow = FALSE;
	show(empty);
	narrow = TRUE;
	note("empty text:");
	show(empty);
	DestroyMenu(empty);
}

static void radio(void)
{
	const HMENU menu = CreatePopupMenu();
	for (UINT index = 0; index < 5; ++index)
		AppendMenuW(menu, index == 3 ? MF_SEPARATOR : MF_STRING, 100 + index, L"x");
	static const struct { UINT first, last, chosen, flags; } calls[] = {{100, 104, 101, 0}, {0, 4, 2, MF_BYPOSITION}, {0, 2, 4, MF_BYPOSITION}, {101, 102, 100, 0},
		{0, 9, 1, MF_BYPOSITION}, {3, 3, 3, MF_BYPOSITION}, {102, 100, 101, 0}, {200, 201, 200, 0}};
	for (int index = 0; index < (int)ARRAYSIZE(calls); ++index) {
		SetLastError(0xdeadbeef);
		note("radio %d", index);
		note(": %d", CheckMenuRadioItem(menu, calls[index].first, calls[index].last, calls[index].chosen, calls[index].flags));
		note(" %d", error());
		for (UINT item = 0; item < 5; ++item) {
			MENUITEMINFOW info = {sizeof info, MIIM_STATE | MIIM_FTYPE};
			GetMenuItemInfoW(menu, item, TRUE, &info);
			note(" %x", info.fType);
			note("/%x", info.fState);
		}
		note("\n");
	}
	DestroyMenu(menu);
	/* The menu's own values. */
	const HMENU outer = CreateMenu(), inner = CreatePopupMenu();
	MENUINFO info = {sizeof info, MIM_STYLE | MIM_MENUDATA | MIM_HELPID | MIM_MAXHEIGHT | MIM_BACKGROUND, 0x84000000, 7, (HBRUSH)5, 9, 11};
	AppendMenuW(outer, MF_POPUP, (UINT_PTR)inner, L"x");
	SetLastError(0xdeadbeef);
	note("menu %d", SetMenuInfo(outer, &info));
	note(" %d", error());
	info.dwStyle = 0;
	GetMenuInfo(outer, &info);
	note(" %x", info.dwStyle);
	note(" %d", info.cyMax);
	note(" %d", (int)(INT_PTR)info.hbrBack);
	note(" %d", GetMenuContextHelpId(outer));
	note(" inner %d", GetMenuContextHelpId(inner));
	info.fMask |= MIM_APPLYTOSUBMENUS;
	note(" %d", SetMenuInfo(outer, &info));
	note(" inner %d", GetMenuContextHelpId(inner));
	info.cbSize = 8;
	SetLastError(0xdeadbeef);
	note(" short %d", GetMenuInfo(outer, &info));
	note(" %d", error());
	note(" %d", SetMenuInfo(outer, &info));
	note(" %d", error());
	info.cbSize = sizeof info;
	info.fMask = 0;
	note(" nothing %d", GetMenuInfo(outer, &info));
	note(" %d", error());
	note(" %d", SetMenuInfo(outer, &info));
	note(" %d\n", error());
	DestroyMenu(outer);
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	bitmap = CreateBitmap(1, 1, 1, 1, NULL);
	other_bitmap = CreateBitmap(2, 2, 1, 1, NULL);
	popup = CreatePopupMenu();
	for (int width = 0; width < 2; ++width) {
		narrow = width == 0;
		inserted();
		changed();
		rewritten();
		edges();
	}
	named();
	hanging();
	radio();
	measured_end();
	return 0;
}
