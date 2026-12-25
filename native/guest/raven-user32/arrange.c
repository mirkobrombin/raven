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
