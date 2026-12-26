/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the picture that follows the pointer while something is dragged, which comctl32.dll draws, and lists that scroll when
 * the pointer rests at their edge. */
#include "items.h"
#include <commctrl.h>

static struct {
	__typeof__(&ImageList_BeginDrag) begin;
	__typeof__(&ImageList_EndDrag) end;
	__typeof__(&ImageList_DragEnter) enter;
	__typeof__(&ImageList_DragLeave) leave;
	__typeof__(&ImageList_DragMove) move;
	__typeof__(&ImageList_DragShowNolock) show;
} drawing;

static BOOL ready(void)
{
	if (!drawing.show) {
		const HMODULE library = LoadLibraryW(L"comctl32.dll");
		drawing.begin = (void *)GetProcAddress(library, "ImageList_BeginDrag");
		drawing.end = (void *)GetProcAddress(library, "ImageList_EndDrag");
		drawing.enter = (void *)GetProcAddress(library, "ImageList_DragEnter");
		drawing.leave = (void *)GetProcAddress(library, "ImageList_DragLeave");
		drawing.move = (void *)GetProcAddress(library, "ImageList_DragMove");
		drawing.show = (void *)GetProcAddress(library, "ImageList_DragShowNolock");
	}
	return drawing.show != NULL;
}

/* The window that is dragged over; leaving names it again. */
static HWND over;

BOOL WINAPI DAD_SetDragImage(HIMAGELIST pictures, POINT *held)
{
	if (!ready())
		return FALSE;
	if (pictures)
		return drawing.begin(pictures, 0, held ? held->x : 0, held ? held->y : 0);
	drawing.end();
	return TRUE;
}

BOOL WINAPI DAD_ShowDragImage(BOOL shown) { return ready() && drawing.show(shown); }
BOOL WINAPI DAD_DragEnterEx(HWND window, const POINT at) { return ready() && drawing.enter(over = window, at.x, at.y); }
BOOL WINAPI DAD_DragMove(POINT at) { return ready() && drawing.move(at.x, at.y); }
BOOL WINAPI DAD_DragLeave(void) { return ready() && drawing.leave(over); }

/* ---- scrolling at the edge ---- */

/* How far a scroll bar may still go to either side. */
static BOOL goes_on(HWND window, int bar, BOOL forward)
{
	SCROLLINFO info = {.cbSize = sizeof info, .fMask = SIF_ALL};
	if (!(GetWindowLongW(window, GWL_STYLE) & (bar == SB_HORZ ? WS_HSCROLL : WS_VSCROLL)) || !GetScrollInfo(window, bar, &info))
		return FALSE;
	return forward ? info.nPos < info.nMax - (int)max(info.nPage, 1) + 1 : info.nPos > info.nMin;
}

/* The pointer has to be slow: its last three places are kept with their times. */
BOOL WINAPI DAD_AutoScroll(HWND window, AUTO_SCROLL_DATA *kept, const POINT *at)
{
	enum { EDGE = 16, SLOW = 2, WAIT = 50 };
	const DWORD now = GetTickCount();
	RECT area;
	if (!kept)
		return FALSE;
	if (!at) {
		ZeroMemory(kept, sizeof *kept);
		return TRUE;
	}
	const int next = kept->iNextSample;
	kept->pts[next] = *at;
	kept->dwTimes[next] = now;
	kept->iNextSample = (next + 1) % ARRAYSIZE(kept->pts);
	kept->bFull |= !kept->iNextSample;
	GetClientRect(window, &area);
	if (!kept->bFull || !PtInRect(&area, *at))
		return FALSE;
	const POINT *const first = &kept->pts[kept->iNextSample];
	const DWORD spent = max(now - kept->dwTimes[kept->iNextSample], 1);
	if ((DWORD)(max(at->x - first->x, first->x - at->x) + max(at->y - first->y, first->y - at->y)) > spent * SLOW || now - kept->dwLastScroll < WAIT)
		return FALSE;
	BOOL scrolled = FALSE;
	for (int bar = SB_HORZ; bar <= SB_VERT; ++bar) {
		const LONG place = bar == SB_HORZ ? at->x : at->y, end = bar == SB_HORZ ? area.right : area.bottom;
		const BOOL back = place < EDGE, forward = place >= end - EDGE;
		if (back == forward || !goes_on(window, bar, forward))
			continue;
		SendMessageW(window, bar == SB_HORZ ? WM_HSCROLL : WM_VSCROLL, forward ? SB_LINEDOWN : SB_LINEUP, 0);
		scrolled = TRUE;
	}
	if (scrolled)
		kept->dwLastScroll = now;
	return scrolled;
}
