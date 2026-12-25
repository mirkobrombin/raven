/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <windows.h>
#include "user32_private.h"

/* Windows laid out over an area: one behind the other, or side by side. An MDI client arranges its documents with the same functions. */

typedef struct {
	HWND *windows;
	UINT count, room, how;
} window_list;

static BOOL arranged(HWND window, UINT how)
{
	return IsWindowVisible(window) && !IsIconic(window) && !((how & MDITILE_SKIPDISABLED) && !IsWindowEnabled(window));
}

static BOOL add_window(window_list *list, HWND window)
{
	if (list->count == list->room) {
		const UINT room = list->room * 2 + 16;
		HWND *const more = list->windows ? HeapReAlloc(GetProcessHeap(), 0, list->windows, room * sizeof *more) : HeapAlloc(GetProcessHeap(), 0, room * sizeof *more);
		if (!more)
			return FALSE;
		list->windows = more;
		list->room = room;
	}
	list->windows[list->count++] = window;
	return TRUE;
}

/* The windows named, or all the children of the parent, from the front one back. On the desktop only windows with a caption move. */
static window_list windows_to_arrange(HWND parent, UINT how, UINT count, const HWND *named)
{
	window_list list = {NULL, 0, 0, how};
	if (named) {
		for (UINT index = 0; index < count; ++index)
			if (arranged(named[index], how) && !add_window(&list, named[index]))
				break;
		return list;
	}
	for (HWND window = GetWindow(parent ? parent : GetDesktopWindow(), GW_CHILD); window; window = GetWindow(window, GW_HWNDNEXT)) {
		if ((!parent || parent == GetDesktopWindow()) && (GetWindowLongW(window, GWL_STYLE) & WS_CAPTION) != WS_CAPTION)
			continue;
		if (arranged(window, how) && !add_window(&list, window))
			break;
	}
	return list;
}

static RECT area_of(HWND parent, const RECT *given)
{
	RECT area;
	if (given)
		return *given;
	if (parent && parent != GetDesktopWindow())
		GetClientRect(parent, &area);
	else
		SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
	return area;
}

/* A maximized window takes its normal size before it moves, and one that cannot be sized keeps its own. */
static void place(HWND window, int left, int top, int width, int height)
{
	const BOOL sized = (GetWindowLongW(window, GWL_STYLE) & WS_THICKFRAME) != 0;
	if (IsZoomed(window))
		ShowWindow(window, SW_SHOWNOACTIVATE);
	SetWindowPos(window, NULL, left, top, width, height, SWP_NOZORDER | SWP_NOACTIVATE | (sized ? 0 : SWP_NOSIZE));
}

WORD WINAPI CascadeWindows(HWND parent, UINT how, const RECT *given, UINT count, const HWND *named)
{
	const RECT area = area_of(parent, given);
	const int step = GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYFRAME), across = area.right - area.left, down = area.bottom - area.top;
	window_list list = windows_to_arrange(parent, how, count, named);
	const int room = max(1, down / 4 / max(1, step));
	/* The front window comes last, below and to the right of the others. */
	for (UINT index = 0; index < list.count; ++index) {
		const int offset = (int)(index % room) * step;
		place(list.windows[list.count - 1 - index], area.left + offset, area.top + offset, across * 3 / 4, down * 3 / 4);
	}
	HeapFree(GetProcessHeap(), 0, list.windows);
	return (WORD)list.count;
}

/* Columns of as many windows each, the last ones with one more; few columns of wide windows for a horizontal tiling. */
WORD WINAPI TileWindows(HWND parent, UINT how, const RECT *given, UINT count, const HWND *named)
{
	const RECT area = area_of(parent, given);
	const int across = area.right - area.left, down = area.bottom - area.top;
	window_list list = windows_to_arrange(parent, how, count, named);
	UINT root = 1, index = 0;
	if (list.count) {
		while ((root + 1) * (root + 1) <= list.count)
			++root;
		const UINT columns = how & MDITILE_HORIZONTAL ? root : (list.count + root - 1) / root;
		const UINT least = list.count / columns, longer = list.count % columns;
		for (UINT column = 0; column < columns; ++column) {
			const UINT rows = least + (column >= columns - longer);
			const int left = area.left + (int)(column * across / columns), right = area.left + (int)((column + 1) * across / columns);
			for (UINT row = 0; row < rows; ++row) {
				const int top = area.top + (int)(row * down / rows), bottom = area.top + (int)((row + 1) * down / rows);
				place(list.windows[index++], left, top, right - left, bottom - top);
			}
		}
	}
	HeapFree(GetProcessHeap(), 0, list.windows);
	return (WORD)list.count;
}

WORD WINAPI CascadeChildWindows(HWND parent, UINT how) { return CascadeWindows(parent, how, NULL, 0, NULL); }
WORD WINAPI TileChildWindows(HWND parent, UINT how) { return TileWindows(parent, how, NULL, 0, NULL); }

/* The minimized children in rows from the bottom left corner. The answer is the height of a row, or 0 when there is none. */
UINT WINAPI ArrangeIconicWindows(HWND parent)
{
	RECT area, icon;
	int left = 0, row = 0, height = 0;
	GetClientRect(parent, &area);
	for (HWND window = GetWindow(parent, GW_CHILD); window; window = GetWindow(window, GW_HWNDNEXT)) {
		if (!IsIconic(window) || !IsWindowVisible(window))
			continue;
		GetWindowRect(window, &icon);
		const int width = icon.right - icon.left;
		height = icon.bottom - icon.top;
		if (left && left + width > area.right) {
			left = 0;
			++row;
		}
		SetWindowPos(window, NULL, left, area.bottom - (row + 1) * height, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		left += width;
	}
	return height;
}

/* Whether a pop-up that belongs to another window shows anywhere. */
BOOL WINAPI AnyPopup(VOID)
{
	for (HWND window = GetWindow(GetDesktopWindow(), GW_CHILD); window; window = GetWindow(window, GW_HWNDNEXT))
		if (GetWindow(window, GW_OWNER) && IsWindowVisible(window))
			return TRUE;
	return FALSE;
}

/* The rectangle a caption's text and icon are drawn in, for windows that draw a caption of their own. */
BOOL WINAPI DrawCaptionTempW(HWND window, HDC dc, const RECT *given, HFONT font, HICON icon, const WCHAR *text, UINT flags)
{
	RECT area = *given;
	const BOOL active = (flags & DC_ACTIVE) != 0;
	const BOOL small = (flags & DC_SMALLCAP) != 0;
	NONCLIENTMETRICSW look = {sizeof look};
	WCHAR title[256];
	HFONT own = NULL;
	if (!(flags & DC_GRADIENT)) {
		FillRect(dc, &area, GetSysColorBrush(flags & DC_INBUTTON ? COLOR_3DFACE : active ? COLOR_ACTIVECAPTION : COLOR_INACTIVECAPTION));
	} else {
		const COLORREF from = GetSysColor(active ? COLOR_ACTIVECAPTION : COLOR_INACTIVECAPTION),
			to = GetSysColor(active ? COLOR_GRADIENTACTIVECAPTION : COLOR_GRADIENTINACTIVECAPTION);
		const int width = area.right - area.left, steps = min(64, max(1, width));
		for (int index = 0; index < steps; ++index) {
			const RECT part = {area.left + index * width / steps, area.top, area.left + (index + 1) * width / steps, area.bottom};
			const int left = steps - 1 - index, whole = max(1, steps - 1);
			const HBRUSH brush = CreateSolidBrush(RGB((GetRValue(from) * left + GetRValue(to) * index) / whole,
				(GetGValue(from) * left + GetGValue(to) * index) / whole, (GetBValue(from) * left + GetBValue(to) * index) / whole));
			FillRect(dc, &part, brush);
			DeleteObject(brush);
		}
	}
	if ((flags & DC_ICON) && !small) {
		const int width = GetSystemMetrics(SM_CXSMICON), height = GetSystemMetrics(SM_CYSMICON);
		if (!icon && window)
			icon = (HICON)SendMessageW(window, WM_GETICON, ICON_SMALL, 0);
		if (!icon && window)
			icon = (HICON)GetClassLongPtrW(window, GCLP_HICONSM);
		if (!icon && window)
			icon = (HICON)GetClassLongPtrW(window, GCLP_HICON);
		if (icon) {
			DrawIconEx(dc, area.left + 2, (area.top + area.bottom - height) / 2, icon, width, height, 0, NULL, DI_NORMAL);
			area.left += width + 4;
		}
	}
	if (flags & DC_TEXT) {
		if (!text) {
			title[0] = 0;
			if (window)
				GetWindowTextW(window, title, ARRAYSIZE(title));
			text = title;
		}
		if (!font && SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof look, &look, 0))
			font = own = CreateFontIndirectW(small ? &look.lfSmCaptionFont : &look.lfCaptionFont);
		const HGDIOBJ before = font ? SelectObject(dc, font) : NULL;
		const COLORREF color = SetTextColor(dc, GetSysColor(flags & DC_INBUTTON ? COLOR_BTNTEXT : active ? COLOR_CAPTIONTEXT : COLOR_INACTIVECAPTIONTEXT));
		const int mode = SetBkMode(dc, TRANSPARENT);
		area.left += 2;
		DrawTextW(dc, text, -1, &area, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_LEFT | DT_END_ELLIPSIS);
		SetBkMode(dc, mode);
		SetTextColor(dc, color);
		if (before)
			SelectObject(dc, before);
		if (own)
			DeleteObject(own);
	}
	return TRUE;
}

BOOL WINAPI DrawCaptionTempA(HWND window, HDC dc, const RECT *area, HFONT font, HICON icon, const char *text, UINT flags)
{
	WCHAR wide[256];
	if (text)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, ARRAYSIZE(wide));
	wide[ARRAYSIZE(wide) - 1] = 0;
	return DrawCaptionTempW(window, dc, area, font, icon, text ? wide : NULL, flags);
}

BOOL WINAPI DrawCaption(HWND window, HDC dc, const RECT *area, UINT flags)
{
	return IsWindow(window) && DrawCaptionTempW(window, dc, area, NULL, NULL, NULL, flags);
}

/* The desktop is one color here, whatever the host shows behind the windows. */
BOOL WINAPI PaintDesktop(HDC dc)
{
	RECT area;
	return GetClipBox(dc, &area) != ERROR && FillRect(dc, &area, GetSysColorBrush(COLOR_DESKTOP));
}

/* Leaves out of a device context what the window will paint later. */
INT WINAPI ExcludeUpdateRgn(HDC dc, HWND window)
{
	const HRGN region = CreateRectRgn(0, 0, 0, 0);
	POINT origin = {0, 0}, own = {0, 0};
	INT kind = GetUpdateRgn(window, region, FALSE);
	if (kind != ERROR) {
		ClientToScreen(window, &origin);
		GetDCOrgEx(dc, &own);
		OffsetRgn(region, origin.x - own.x, origin.y - own.y);
		kind = ExtSelectClipRgn(dc, region, RGN_DIFF);
	}
	DeleteObject(region);
	return kind;
}
