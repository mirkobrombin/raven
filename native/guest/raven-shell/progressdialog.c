/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the window that shows how far a long operation is (CLSID_ProgressDialog). It lives on a thread of its own, so
 * that it answers while the program works; what the program says is kept under a lock and the window is asked to show it. */
#include "object.h"

#define MARGIN 11
#define LINES 3
#define WM_SHOW_STATE (WM_APP + 1)
#define WM_FINISH (WM_APP + 2)

enum { ID_BAR = 100, ID_LINE = 110 };

typedef struct {
	Object object;
	Face face, place;
	SRWLOCK lock;
	HWND window, owner;
	HANDLE thread, ready;
	DWORD flags;
	ULONGLONG done, total, started, paused, waited;
	WCHAR title[128], lines[LINES][MAX_PATH], refusal[MAX_PATH];
	BOOL compact[LINES], cancelled;
} Progress;

#define SELF(face) OBJECT_OF(Progress, face)

/* ---- the window ---- */

static void place_parts(HWND window)
{
	RECT client;
	GetClientRect(window, &client);
	const int width = client.right - 2 * MARGIN;
	for (int line = 0; line < 2; ++line)
		MoveWindow(GetDlgItem(window, ID_LINE + line), MARGIN, MARGIN + line * 18, width, 16, TRUE);
	MoveWindow(GetDlgItem(window, ID_BAR), MARGIN, MARGIN + 42, width, 16, TRUE);
	MoveWindow(GetDlgItem(window, ID_LINE + 2), MARGIN, MARGIN + 66, width, 16, TRUE);
	MoveWindow(GetDlgItem(window, IDCANCEL), client.right - MARGIN - 80, client.bottom - MARGIN - 24, 80, 24, TRUE);
}

static void make_parts(const Progress *self, HWND window)
{
	const HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(window, GWLP_HINSTANCE);
	const HFONT font = GetStockObject(DEFAULT_GUI_FONT);
	const DWORD bar = self->flags & PROGDLG_NOPROGRESSBAR ? 0 : self->flags & PROGDLG_MARQUEEPROGRESS ? WS_VISIBLE | PBS_MARQUEE : WS_VISIBLE;
	for (int line = 0; line < LINES; ++line)
		CreateWindowExW(0, L"Static", L"", WS_CHILD | WS_VISIBLE | SS_NOPREFIX, 0, 0, 0, 0, window, (HMENU)(INT_PTR)(ID_LINE + line), instance, NULL);
	CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | bar, 0, 0, 0, 0, window, (HMENU)ID_BAR, instance, NULL);
	if (!(self->flags & PROGDLG_NOCANCEL))
		CreateWindowExW(0, L"Button", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0, window, (HMENU)IDCANCEL, instance, NULL);
	for (HWND part = GetWindow(window, GW_CHILD); part; part = GetWindow(part, GW_HWNDNEXT))
		SendMessageW(part, WM_SETFONT, (WPARAM)font, FALSE);
	SendDlgItemMessageW(window, ID_BAR, PBM_SETRANGE32, 0, 1000);
	if (self->flags & PROGDLG_MARQUEEPROGRESS)
		SendDlgItemMessageW(window, ID_BAR, PBM_SETMARQUEE, TRUE, 50);
	place_parts(window);
}

/* What is left, by how long the part that is done took. */
static void describe_time(const Progress *self, WCHAR *out, UINT capacity)
{
	const ULONGLONG now = self->paused ? self->paused : GetTickCount64(), spent = now - self->started - self->waited;
	ULONGLONG left;
	if (!self->total || self->done < self->total / 100 || !self->done || spent < 2000) {
		lstrcpynW(out, L"Calculating time remaining...", (int)capacity);
		return;
	}
	left = (ULONGLONG)((double)spent * (double)(self->total - min(self->done, self->total)) / (double)self->done / 1000) + 1;
	if (left < 60)
		wnsprintfW(out, capacity, L"About %u seconds remaining", (UINT)left);
	else if (left < 5400)
		wnsprintfW(out, capacity, L"About %u minutes remaining", (UINT)((left + 30) / 60));
	else
		wnsprintfW(out, capacity, L"About %u hours remaining", (UINT)((left + 1800) / 3600));
}

static void show_text(HWND part, const WCHAR *text)
{
	WCHAR shown[MAX_PATH];
	GetWindowTextW(part, shown, MAX_PATH);
	if (lstrcmpW(shown, text))
		SetWindowTextW(part, text);
}

static void show_state(Progress *self)
{
	WCHAR title[128], lines[LINES][MAX_PATH];
	BOOL compact[LINES];
	int filled;
	AcquireSRWLockShared(&self->lock);
	lstrcpynW(title, self->title, ARRAYSIZE(title));
	memcpy(lines, self->lines, sizeof lines);
	memcpy(compact, self->compact, sizeof compact);
	if (self->cancelled && self->refusal[0]) {
		lstrcpynW(lines[2], self->refusal, MAX_PATH);
		lines[0][0] = lines[1][0] = 0;
	} else if ((self->flags & PROGDLG_AUTOTIME) && !(self->flags & PROGDLG_NOTIME)) {
		describe_time(self, lines[2], MAX_PATH);
	}
	filled = self->total ? (int)((double)min(self->done, self->total) * 1000 / (double)self->total) : 0;
	ReleaseSRWLockShared(&self->lock);
	show_text(self->window, title);
	for (int line = 0; line < LINES; ++line) {
		const HWND part = GetDlgItem(self->window, ID_LINE + line);
		if (compact[line]) {
			RECT room;
			const HDC dc = GetDC(part);
			const HGDIOBJ font = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
			GetClientRect(part, &room);
			PathCompactPathW(dc, lines[line], (UINT)room.right);
			SelectObject(dc, font);
			ReleaseDC(part, dc);
		}
		show_text(part, lines[line]);
	}
	if (!(self->flags & PROGDLG_MARQUEEPROGRESS))
		SendDlgItemMessageW(self->window, ID_BAR, PBM_SETPOS, (WPARAM)filled, 0);
}

static LRESULT CALLBACK progress_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	Progress *const self = (Progress *)GetWindowLongPtrW(window, GWLP_USERDATA);
	switch (message) {
	case WM_COMMAND:
		if (LOWORD(wparam) != IDCANCEL)
			break;
		/* fall through */
	case WM_CLOSE:
		if (self->flags & PROGDLG_NOCANCEL)
			return 0;
		self->cancelled = TRUE;
		EnableWindow(GetDlgItem(window, IDCANCEL), FALSE);
		show_state(self);
		return 0;
	case WM_SHOW_STATE:
	case WM_TIMER:
		show_state(self);
		return 0;
	case WM_SIZE:
		place_parts(window);
		return 0;
	case WM_FINISH:
		DestroyWindow(window);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}
