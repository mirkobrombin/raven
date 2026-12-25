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

static INT_PTR CALLBACK pick_proc(HWND dialog, UINT message, WPARAM first, LPARAM second)
{
	icon_choice *self = (icon_choice *)GetWindowLongPtrW(dialog, DWLP_USER);
	switch (message) {
	case WM_MEASUREITEM:
		((MEASUREITEMSTRUCT *)second)->itemHeight = GetSystemMetrics(SM_CYICON) + 8;
		return TRUE;
	case WM_INITDIALOG:
		self = (icon_choice *)second;
		SetWindowLongPtrW(dialog, DWLP_USER, second);
		SendDlgItemMessageW(dialog, ID_ICONS, LB_SETCOLUMNWIDTH, max(CELL, GetSystemMetrics(SM_CXICON) + 8), 0);
		SendDlgItemMessageW(dialog, ID_FILE, EM_LIMITTEXT, min(self->room, MAX_PATH) - 1, 0);
		SetDlgItemTextW(dialog, ID_FILE, self->file);
		show_icons(dialog, self);
		SetFocus(GetDlgItem(dialog, ID_ICONS));
		return FALSE;
	case WM_DRAWITEM:
		draw_icon((const DRAWITEMSTRUCT *)second);
		return TRUE;
	case WM_COMMAND:
		break;
	default:
		return FALSE;
	}
	const WORD id = LOWORD(first);
	if (id == ID_BROWSE) {
		WCHAR path[MAX_PATH] = L"";
		if (GetFileNameFromBrowse(dialog, path, min(self->room, MAX_PATH), NULL, L"ico", L"Icon files\0*.ico;*.exe;*.dll;*.icl\0All files\0*.*\0", L"Change Icon")) {
			SetDlgItemTextW(dialog, ID_FILE, path);
			self->index = 0;
			show_icons(dialog, self);
		}
	} else if (id == IDOK && GetFocus() == GetDlgItem(dialog, ID_FILE)) {
		/* Enter in the name shows what that file has. */
		self->index = 0;
		show_icons(dialog, self);
		SetFocus(GetDlgItem(dialog, ID_ICONS));
	} else if (id == IDOK || (id == ID_ICONS && HIWORD(first) == LBN_DBLCLK)) {
		const LRESULT at = SendDlgItemMessageW(dialog, ID_ICONS, LB_GETCURSEL, 0, 0);
		if (at < 0)
			return TRUE;
		GetDlgItemTextW(dialog, ID_FILE, self->file, self->room);
		self->index = (int)at;
		EndDialog(dialog, IDOK);
	} else if (id == IDCANCEL)
		EndDialog(dialog, IDCANCEL);
	else
		return FALSE;
	return TRUE;
}

int WINAPI PickIconDlg(HWND window, WCHAR *file, UINT room, int *index)
{
	if (!file || !room || !index)
		return FALSE;
	Template *const made = ALLOC(sizeof *made);
	if (!made)
		return FALSE;
	icon_choice self = {.file = file, .room = room, .index = *index};
	template_begin(made, L"Change Icon", 200, 184);
	template_item(made, CLASS_STATIC, L"&Look for icons in this file:", 100, SS_LEFT, 7, 7, 186, 9);
	template_item(made, CLASS_EDIT, L"", ID_FILE, ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 7, 18, 130, 13);
	template_item(made, CLASS_BUTTON, L"&Browse...", ID_BROWSE, WS_TABSTOP, 143, 17, 50, 14);
	template_item(made, CLASS_STATIC, L"&Select an icon from the list below:", 100, SS_LEFT, 7, 40, 186, 9);
	template_item(made, CLASS_LISTBOX, L"", ID_ICONS, LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_MULTICOLUMN | WS_BORDER | WS_HSCROLL | WS_TABSTOP, 7, 51, 186, 104);
	template_item(made, CLASS_BUTTON, L"OK", IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP, 89, 163, 50, 14);
	template_item(made, CLASS_BUTTON, L"Cancel", IDCANCEL, WS_TABSTOP, 143, 163, 50, 14);
	const INT_PTR answer = DialogBoxIndirectParamW(GetModuleHandleW(NULL), (const DLGTEMPLATE *)made->words, window, pick_proc, (LPARAM)&self);
	free_icons(&self);
	FREE(made);
	if (answer != IDOK)
		return FALSE;
	*index = self.index;
	return TRUE;
}

/* ---- the system's lists ---- */

typedef struct cached_icon {
	struct cached_icon *next;
	int index, place;
	WCHAR file[];
} cached_icon;

static cached_icon *cached;
static SRWLOCK cache_lock = SRWLOCK_INIT;
