/* The tiles of a list view and the cells of its small icons: how large they are, where the next one goes and what a tile shows. The exit
   code names the first check that failed. */
#include <windows.h>
#include <commctrl.h>

#include "sixth_controls.h"

enum { picture = 32 };

static HWND list;
static TEXTMETRICW letters;

static LRESULT tell(UINT message, WPARAM wparam, LPARAM lparam)
{
	return SendMessageW(list, message, wparam, lparam);
}

static RECT area_of(int index, int kind)
{
	RECT area = {kind};
	tell(LVM_GETITEMRECT, index, (LPARAM)&area);
	return area;
}

static void make_list(HWND panel)
{
	list = CreateWindowExW(0, WC_LISTVIEWW, NULL, WS_CHILD | WS_VISIBLE | LVS_ICON, 0, 0, 200, 300, panel, NULL, NULL, NULL);
	HFONT font = GetStockObject(DEFAULT_GUI_FONT);
	tell(WM_SETFONT, (WPARAM)font, FALSE);
	HDC dc = GetDC(list);
	SelectObject(dc, font);
	GetTextMetricsW(dc, &letters);
	ReleaseDC(list, dc);
}

static int add_item(int index, const WCHAR *name)
{
	UINT columns[2] = {2, 1};
	LVITEMW item = {LVIF_TEXT | LVIF_COLUMNS, index};
	item.pszText = (WCHAR *)name;
	item.cColumns = 2;
	item.puColumns = columns;
	return (int)tell(LVM_INSERTITEMW, 0, (LPARAM)&item);
}

static int check_tiles(void)
{
	LVTILEVIEWINFO tiles = {sizeof(tiles), LVTVIM_TILESIZE | LVTVIM_COLUMNS};
	UINT columns[4] = {0};
	LVTILEINFO one = {sizeof(one), 1, 4, columns};
	const int high = 2 * letters.tmHeight + 4;
	tell(LVM_SETIMAGELIST, LVSIL_NORMAL, (LPARAM)ImageList_Create(picture, picture, ILC_COLOR32, 1, 1));
	if (tell(LVM_SETVIEW, LV_VIEW_TILE, 0) != 1 || tell(LVM_GETVIEW, 0, 0) != LV_VIEW_TILE)
		return 3;
	if (!tell(LVM_GETTILEVIEWINFO, 0, (LPARAM)&tiles) || tiles.cLines != 1 || tiles.sizeTile.cy != (high > picture + 4 ? high : picture + 4))
		return 4;
	if (tiles.sizeTile.cx != picture + 20 * ((letters.tmMaxCharWidth + 2) / 3) + 8)
		return 5;
	if (!tell(LVM_GETTILEINFO, 0, (LPARAM)&one) || one.cColumns != 2 || columns[0] != 2 || columns[1] != 1)
		return 6;
	/* A size of the program's own: two go beside each other and the third starts a row. */
	tiles.dwFlags = LVTVIF_FIXEDSIZE;
	tiles.sizeTile.cx = 90;
	tiles.sizeTile.cy = 80;
	if (!tell(LVM_SETTILEVIEWINFO, 0, (LPARAM)&tiles))
		return 7;
	const RECT first = area_of(0, LVIR_BOUNDS), second = area_of(1, LVIR_BOUNDS), third = area_of(2, LVIR_BOUNDS);
	if (first.right - first.left != 90 || first.bottom - first.top != 80 || second.left != first.right || second.top != first.top || third.left != first.left || third.top != first.bottom)
		return 8;
	RECT label = area_of(0, LVIR_LABEL);
	if (label.left <= area_of(0, LVIR_ICON).right || label.bottom - label.top != 2 * letters.tmHeight)
		return 9;
	tiles.cLines = 5;
	tell(LVM_SETTILEVIEWINFO, 0, (LPARAM)&tiles);
	label = area_of(0, LVIR_LABEL);
	return label.bottom - label.top == 3 * letters.tmHeight ? 0 : 10;
}

/* The second name is wider than a cell and narrower than two: it starts a row of its own and the third comes under it. */
static int check_small(void)
{
	const int cell = 16 * letters.tmAveCharWidth, row = letters.tmHeight + 4;
	const int wide = (int)tell(LVM_GETSTRINGWIDTHW, 0, (LPARAM)L"A name for small icons") - 12;
	POINT at[3];
	if (tell(LVM_SETVIEW, LV_VIEW_SMALLICON, 0) != 1 || tell(LVM_GETITEMSPACING, TRUE, 0) != MAKELONG(cell, row))
		return 11;
	for (int index = 0; index < 3; index++)
		tell(LVM_GETITEMPOSITION, index, (LPARAM)&at[index]);
	if (wide + 4 <= cell || at[1].x != at[0].x || at[1].y != at[0].y + row || at[2].x != at[0].x || at[2].y != at[1].y + row)
		return 12;
	const RECT whole = area_of(1, LVIR_BOUNDS);
	return whole.left == at[1].x && whole.right == whole.left + wide + 4 ? 0 : 13;
}

int raven_entry(void)
{
	INITCOMMONCONTROLSEX classes = {sizeof classes, ICC_LISTVIEW_CLASSES};
	ULONG_PTR cookie;
	InitCommonControlsEx(&classes);
	HWND panel = CreateWindowExW(0, L"Static", L"tiles", WS_POPUP | WS_VISIBLE, 0, 0, 300, 300, NULL, NULL, NULL, NULL);
	make_list(panel);
	if (tell(LVM_SETVIEW, LV_VIEW_TILE, 0) != -1)
		return 1;
	DestroyWindow(list);
	if (!ActivateActCtx(sixth_version(), &cookie) || !InitCommonControlsEx(&classes))
		return 2;
	make_list(panel);
	add_item(0, L"One");
	add_item(1, L"A name for small icons");
	add_item(2, L"Three");
	int failed = check_tiles();
	if (!failed)
		failed = check_small();
	DestroyWindow(panel);
	return failed;
}
