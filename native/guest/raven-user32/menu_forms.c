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
