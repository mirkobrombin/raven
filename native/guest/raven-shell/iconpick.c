/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the window an icon is chosen in out of the ones a file has, and the icons programs add to the system's lists. */
#include "items.h"
#include "commdlg.h"

UINT WINAPI PrivateExtractIconsW(LPCWSTR, int, int, int, HICON *, UINT *, UINT, UINT);

/* ---- the window ---- */

enum { ID_FILE = 101, ID_ICONS, ID_BROWSE, CELL = 40 };

typedef struct {
	WCHAR *file;
	UINT room;
	int index;
	HICON *icons;
	UINT count;
} icon_choice;

static void free_icons(icon_choice *self)
{
	for (UINT index = 0; index < self->count; ++index)
		if (self->icons[index])
			DestroyIcon(self->icons[index]);
	if (self->icons)
		FREE(self->icons);
	self->icons = NULL;
	self->count = 0;
}

static void show_icons(HWND dialog, icon_choice *self)
{
	WCHAR named[MAX_PATH], path[MAX_PATH];
	const HWND list = GetDlgItem(dialog, ID_ICONS);
	free_icons(self);
	SendMessageW(list, LB_RESETCONTENT, 0, 0);
	GetDlgItemTextW(dialog, ID_FILE, named, ARRAYSIZE(named));
	if (*named && ExpandEnvironmentStringsW(named, path, ARRAYSIZE(path)) <= ARRAYSIZE(path)) {
		const UINT count = ExtractIconExW(path, -1, NULL, NULL, 0);
		if (count && count < 0x7fff && (self->icons = ALLOC(count * sizeof *self->icons)))
			self->count = min(count, ExtractIconExW(path, 0, self->icons, NULL, count));
	}
	for (UINT index = 0; index < self->count; ++index)
		SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)self->icons[index]);
	SendMessageW(list, LB_SETCURSEL, self->index >= 0 && self->index < (int)self->count ? self->index : 0, 0);
}

static void draw_icon(const DRAWITEMSTRUCT *item)
{
	if (item->itemID == (UINT)-1)
		return;
	FillRect(item->hDC, &item->rcItem, GetSysColorBrush(item->itemState & ODS_SELECTED ? COLOR_HIGHLIGHT : COLOR_WINDOW));
	const int width = GetSystemMetrics(SM_CXICON), height = GetSystemMetrics(SM_CYICON);
	DrawIconEx(item->hDC, (item->rcItem.left + item->rcItem.right - width) / 2, (item->rcItem.top + item->rcItem.bottom - height) / 2, (HICON)item->itemData, width,
		height, 0, NULL, DI_NORMAL);
	if (item->itemState & ODS_FOCUS)
		DrawFocusRect(item->hDC, &item->rcItem);
}
