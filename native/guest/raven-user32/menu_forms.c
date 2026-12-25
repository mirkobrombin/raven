/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <stddef.h>
#include <windows.h>
#include "user32_private.h"

/* Menus: the narrow forms of the calls on an item, the older call that does them all, and menus from a template in memory. */

static BOOL item_has_text(const MENUITEMINFOA *item)
{
	return (item->fMask & MIIM_STRING) || ((item->fMask & MIIM_TYPE) && !(item->fType & (MFT_BITMAP | MFT_SEPARATOR | MFT_OWNERDRAW)));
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
	if (item_has_text(given) && given->dwTypeData && !(*text = wide_copy(given->dwTypeData)))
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
	const BOOL texted = (asked->fMask & MIIM_STRING) || ((asked->fMask & MIIM_TYPE) && !(item.fType & (MFT_BITMAP | MFT_SEPARATOR | MFT_OWNERDRAW)));
	if (texted) {
		item.dwTypeData = text = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (item.cch + 1) * sizeof(WCHAR));
		if (!text)
			return FALSE;
		++item.cch;
		GetMenuItemInfoW(menu, which, by_position, &item);
	}
	CopyMemory(asked, &item, size);
	if (texted) {
		const int length = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL) - 1;
		asked->dwTypeData = buffer;
		asked->cch = length;
		if (buffer && room) {
			char *const narrow = HeapAlloc(GetProcessHeap(), 0, length + 1);
			if (narrow) {
				WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, length + 1, NULL, NULL);
				lstrcpynA(buffer, narrow, room);
				asked->cch = min((UINT)length, room - 1);
				HeapFree(GetProcessHeap(), 0, narrow);
			}
		}
		HeapFree(GetProcessHeap(), 0, text);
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
