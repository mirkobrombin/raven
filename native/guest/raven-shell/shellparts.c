/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: parts programs that look like the shell are made of: menus put together, pages other programs add to a sheet,
 * properties in the code page of their storage, and how folders are shown. */
#define SSF_SHOWSTATUSBAR 0x04000000
#include "items.h"
#include <prsht.h>
#include <commctrl.h>

/* ---- menus ---- */

static BOOL is_line(HMENU menu, int place)
{
	return place >= 0 && place < GetMenuItemCount(menu) && GetMenuState(menu, (UINT)place, MF_BYPOSITION) & MF_SEPARATOR;
}

/* Puts the items of one menu in another, with their numbers moved up; answers the number after the highest one. A line that would come first
 * or after another is left out, but those between the items stay as they are, and the menus below are copies. */
UINT WINAPI Shell_MergeMenus(HMENU to, HMENU from, UINT place, UINT added, UINT highest, ULONG flags)
{
	UINT answer = added;
	if (!to || !from)
		return answer;
	place = min(place, (UINT)GetMenuItemCount(to));
	const BOOL parted = !place || is_line(to, (int)place - 1), more_after = place < (UINT)GetMenuItemCount(to) && !is_line(to, (int)place);
	if (flags & MM_ADDSEPARATOR && !parted && !is_line(from, 0))
		InsertMenuW(to, place++, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
	for (int index = 0, last = GetMenuItemCount(from); index < last; ++index) {
		WCHAR text[256] = L"";
		MENUITEMINFOW item = {.cbSize = sizeof item, .fMask = MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_CHECKMARKS | MIIM_FTYPE | MIIM_DATA | MIIM_STRING | MIIM_BITMAP,
			.dwTypeData = text, .cch = ARRAYSIZE(text)};
		if (!GetMenuItemInfoW(from, (UINT)index, TRUE, &item))
			continue;
		const BOOL line = (item.fType & MFT_SEPARATOR) != 0, numbered = !line && (!item.hSubMenu || flags & MM_SUBMENUSHAVEIDS);
		if (line && !index && parted && !(flags & MM_DONTREMOVESEPS))
			continue;
		if (numbered && (item.wID > highest || item.wID + added > highest))
			continue;
		if (numbered) {
			item.wID += added;
			answer = max(answer, item.wID + 1);
		} else if (!line) {
			item.fMask &= ~MIIM_ID;
		}
		if (item.hSubMenu) {
			const HMENU below = CreatePopupMenu();
			const UINT most = Shell_MergeMenus(below, item.hSubMenu, 0, added, highest, flags & MM_SUBMENUSHAVEIDS);
			item.hSubMenu = below;
			answer = max(answer, most);
		}
		if (InsertMenuItemW(to, place, TRUE, &item))
			++place;
	}
	if (flags & MM_ADDSEPARATOR && more_after)
		InsertMenuW(to, place, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
	return answer;
}

/* ---- pages of a sheet ---- */

/* The objects of the classes a key lists that add pages. */
typedef struct {
	UINT count, room;
	IShellPropSheetExt *handlers[1];
} PageHandlers;

static IShellPropSheetExt *open_handler(HKEY key, const WCHAR *name, IDataObject *data)
{
	WCHAR text[64] = L"";
	LONG size = sizeof text;
	CLSID class;
	IShellPropSheetExt *handler = NULL;
	IShellExtInit *start = NULL;
	if (RegQueryValueW(key, name, text, &size) || !*text)
		lstrcpynW(text, name, ARRAYSIZE(text));
	if (FAILED(CLSIDFromString(text, &class)) || FAILED(CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, &IID_IShellPropSheetExt, (void **)&handler)))
		return NULL;
	if (SUCCEEDED(IShellPropSheetExt_QueryInterface(handler, &IID_IShellExtInit, (void **)&start))) {
		const HRESULT status = IShellExtInit_Initialize(start, NULL, data, key);
		IShellExtInit_Release(start);
		if (FAILED(status)) {
			IShellPropSheetExt_Release(handler);
			return NULL;
		}
	}
	return handler;
}
