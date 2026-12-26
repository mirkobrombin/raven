/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <stddef.h>
#include <windows.h>
#include "user32_private.h"

/* Menus: the narrow forms of the calls on an item, the older call that does them all, and menus from a template in memory. */

/* What the wide call is asked decides what is wrong with a mask, so an item that is told of twice has no text here. */
static BOOL item_has_text(UINT mask, UINT type)
{
	return mask & MIIM_TYPE ? !(mask & MIIM_STRING) && !(type & (MFT_BITMAP | MFT_SEPARATOR | MFT_OWNERDRAW)) : (mask & MIIM_STRING) != 0;
}

static WCHAR *wide_copy(const char *text)
{
	const int size = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	WCHAR *const copy = HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR));
	if (copy)
		MultiByteToWideChar(CP_ACP, 0, text, -1, copy, size);
	return copy;
}

/* A structure of the size before the bitmap field was added is taken as well. */
static BOOL widen_item(const MENUITEMINFOA *given, MENUITEMINFOW *item, WCHAR **text)
{
	ZeroMemory(item, sizeof *item);
	*text = NULL;
	if (!given || (given->cbSize != sizeof *given && given->cbSize != offsetof(MENUITEMINFOA, hbmpItem))) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	CopyMemory(item, given, given->cbSize);
	if (item_has_text(given->fMask, given->fType) && given->dwTypeData && !(*text = wide_copy(given->dwTypeData)))
		return FALSE;
	if (*text)
		item->dwTypeData = *text;
	return TRUE;
}

BOOL WINAPI InsertMenuItemA(HMENU menu, UINT before, BOOL by_position, const MENUITEMINFOA *given)
{
	MENUITEMINFOW item;
	WCHAR *text;
	const BOOL done = widen_item(given, &item, &text) && InsertMenuItemW(menu, before, by_position, &item);
	HeapFree(GetProcessHeap(), 0, text);
	return done;
}

BOOL WINAPI SetMenuItemInfoA(HMENU menu, UINT which, BOOL by_position, const MENUITEMINFOA *given)
{
	MENUITEMINFOW item;
	WCHAR *text;
	const BOOL done = widen_item(given, &item, &text) && SetMenuItemInfoW(menu, which, by_position, &item);
	HeapFree(GetProcessHeap(), 0, text);
	return done;
}

/* The text goes to the caller's buffer as far as it fits; without one only its length is told. */
BOOL WINAPI GetMenuItemInfoA(HMENU menu, UINT which, BOOL by_position, MENUITEMINFOA *asked)
{
	MENUITEMINFOW item = {0};
	char *const buffer = asked ? asked->dwTypeData : NULL;
	WCHAR *text = NULL;
	if (!asked || (asked->cbSize != sizeof *asked && asked->cbSize != offsetof(MENUITEMINFOA, hbmpItem))) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	const UINT size = asked->cbSize, room = asked->cch;
	CopyMemory(&item, asked, size);
	item.dwTypeData = NULL;
	item.cch = 0;
	if (!GetMenuItemInfoW(menu, which, by_position, &item))
		return FALSE;
	const BOOL texted = item_has_text(asked->fMask, item.fType);
	if (texted) {
		item.dwTypeData = text = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (item.cch + 1) * sizeof(WCHAR));
		if (!text)
			return FALSE;
		++item.cch;
		GetMenuItemInfoW(menu, which, by_position, &item);
	}
	const UINT mask = asked->fMask;
	CopyMemory(asked, &item, size);
	if (texted) {
		int length = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL) - 1;
		asked->dwTypeData = NULL;
		if (buffer && room) {
			char *const narrow = HeapAlloc(GetProcessHeap(), 0, length + 1);
			if (narrow) {
				WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, length + 1, NULL, NULL);
				lstrcpynA(buffer, narrow, room);
				HeapFree(GetProcessHeap(), 0, narrow);
			}
			length = min(length, (int)room - 1);
			if (length || !(mask & MIIM_TYPE))
				asked->dwTypeData = buffer;
		}
		asked->cch = length;
		HeapFree(GetProcessHeap(), 0, text);
	} else if (!(mask & MIIM_TYPE)) {
		/* What was not asked for stays as it was. */
		asked->dwTypeData = buffer;
		asked->cch = room;
	}
	return TRUE;
}

BOOL WINAPI ChangeMenuW(HMENU menu, UINT position, const WCHAR *data, UINT id, UINT flags)
{
	if (flags & MF_APPEND)
		return AppendMenuW(menu, flags & ~MF_APPEND, id, data);
	if (flags & MF_DELETE)
		return DeleteMenu(menu, position, flags & ~MF_DELETE);
	if (flags & MF_CHANGE)
		return ModifyMenuW(menu, position, flags & ~MF_CHANGE, id, data);
	if (flags & MF_REMOVE)
		return RemoveMenu(menu, flags & MF_BYPOSITION ? position : (UINT)id, flags & ~MF_REMOVE);
	return InsertMenuW(menu, position, flags, id, data);
}

BOOL WINAPI ChangeMenuA(HMENU menu, UINT position, const char *data, UINT id, UINT flags)
{
	const BOOL texted = data && !(flags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR | MF_DELETE | MF_REMOVE));
	WCHAR *const text = texted ? wide_copy(data) : NULL;
	const BOOL done = ChangeMenuW(menu, position, texted ? text : (const WCHAR *)data, id, flags);
	HeapFree(GetProcessHeap(), 0, text);
	return done;
}

/* The items of one popup of the first kind of template; what follows them comes back. The last item of each says so. */
static const WORD *add_items(HMENU menu, const WORD *at)
{
	WORD flags;
	do {
		flags = *at++;
		const UINT_PTR id = flags & MF_POPUP ? 0 : *at++;
		const WCHAR *const text = (const WCHAR *)at;
		at += lstrlenW(text) + 1;
		if (flags & MF_POPUP) {
			const HMENU popup = CreatePopupMenu();
			at = add_items(popup, at);
			AppendMenuW(menu, (flags & ~MF_END) | MF_POPUP, (UINT_PTR)popup, text);
		} else if (!id && !*text && !(flags & ~MF_END)) {
			AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
		} else {
			AppendMenuW(menu, flags & ~MF_END, id, text);
		}
	} while (!(flags & MF_END));
	return at;
}

/* The items of the extended template: type, state, 32-bit identifier, and a help identifier before the items of a popup. */
static const BYTE *add_extended_items(HMENU menu, const BYTE *at, const BYTE *start)
{
	enum { POPUP = 1, LAST = 0x80 };
	WORD kind;
	do {
		MENUITEMINFOW item = {sizeof item, MIIM_FTYPE | MIIM_STATE | MIIM_ID};
		item.fType = ((const DWORD *)at)[0];
		item.fState = ((const DWORD *)at)[1];
		item.wID = ((const DWORD *)at)[2];
		kind = *(const WORD *)(at + 12);
		item.dwTypeData = (WCHAR *)(at + 14);
		at += 14 + (lstrlenW(item.dwTypeData) + 1) * sizeof(WCHAR);
		at = start + ((at - start + 3) & ~(SIZE_T)3);
		if (*item.dwTypeData)
			item.fMask |= MIIM_STRING;
		else if (!(kind & POPUP) && !item.wID)
			item.fType |= MFT_SEPARATOR;
		if (kind & POPUP) {
			item.fMask |= MIIM_SUBMENU;
			item.hSubMenu = CreatePopupMenu();
			SetMenuContextHelpId(item.hSubMenu, *(const DWORD *)at);
			at = add_extended_items(item.hSubMenu, at + 4, start);
		}
		InsertMenuItemW(menu, (UINT)-1, TRUE, &item);
	} while (!(kind & LAST));
	return at;
}

HMENU WINAPI LoadMenuIndirectW(const MENUTEMPLATEW *template)
{
	const WORD *const words = template;
	if (!words || words[0] > 1) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	const HMENU menu = CreateMenu();
	if (!menu)
		return NULL;
	/* The items start after an offset: from the fourth byte in the first kind and from the end of the offset itself in the second. */
	if (words[0] == 0) {
		add_items(menu, (const WORD *)((const BYTE *)words + 4 + words[1]));
	} else {
		SetMenuContextHelpId(menu, *(const DWORD *)(words + 2));
		add_extended_items(menu, (const BYTE *)words + 4 + words[1], (const BYTE *)words);
	}
	return menu;
}

HMENU WINAPI LoadMenuIndirectA(const MENUTEMPLATEA *template) { return LoadMenuIndirectW(template); }

INT WINAPI MenuItemFromPoint(HWND window, HMENU menu, POINT point)
{
	const int count = GetMenuItemCount(menu);
	RECT area;
	for (int index = 0; index < count; ++index)
		if (GetMenuItemRect(window, menu, index, &area) && PtInRect(&area, point))
			return index;
	return -1;
}
