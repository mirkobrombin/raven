/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The window class of msvfw32 that plays a film by itself, with a bar of controls below it: what each of its messages answers, the size it gives itself,
 * and what it tells the window it belongs to. */
#include <windows.h>
#include <mmsystem.h>
#include <digitalv.h>
#include <vfw.h>
#include "made_film.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "film_window_answers.inc"
#endif

static HWND stage;
static int modes, positions, sizes, media, errors, last_mode, playing;
static WCHAR shown_media[MAX_PATH];

static LRESULT WINAPI procedure(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	switch (message) {
	case MCIWNDM_NOTIFYMODE:
		++modes, last_mode = (int)lengthy, playing += lengthy == MCI_MODE_PLAY;
		return 0;
	case MCIWNDM_NOTIFYPOS: ++positions; return 0;
	case MCIWNDM_NOTIFYSIZE: ++sizes; return 0;
	case MCIWNDM_NOTIFYMEDIA:
		++media;
		if (lengthy)
			lstrcpynW(shown_media, (const WCHAR *)lengthy, MAX_PATH);
		else
			shown_media[0] = 0;
		return 0;
	case MCIWNDM_NOTIFYERROR: ++errors; return 0;
	}
	return DefWindowProcW(window, message, wide, lengthy);
}

static void turn(int milliseconds)
{
	const DWORD until = GetTickCount() + milliseconds;
	MSG message;
	for (;;) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		const LONG left = (LONG)(until - GetTickCount());
		if (left <= 0)
			return;
		MsgWaitForMultipleObjects(0, NULL, FALSE, left, QS_ALLINPUT);
	}
}

static void sides(const char *what, HWND window)
{
	RECT whole, inner;
	GetWindowRect(window, &whole);
	GetClientRect(window, &inner);
	note("%s %dx%d inner %dx%d\n", what, whole.right - whole.left, whole.bottom - whole.top, inner.right, inner.bottom);
}

static BOOL CALLBACK child(HWND window, LPARAM parameter)
{
	WCHAR name[80];
	RECT place;
	GetClassNameW(window, name, 80);
	GetWindowRect(window, &place);
	MapWindowPoints(NULL, (HWND)parameter, (POINT *)&place, 2);
	note("child [%S", name);
	note("] id %d", GetDlgCtrlID(window));
	note(" style %x", (UINT)GetWindowLongW(window, GWL_STYLE));
	note(" at %d", place.left);
	note(" %d", place.top);
	note(" %d", place.right);
	note(" %d", place.bottom);
	note("\n");
	return TRUE;
}

static void counts(const char *what)
{
	note("%s: modes %d sizes %d media %d errors %d last %d [%S]\n", what, modes, sizes, media, errors, last_mode, shown_media);
	modes = positions = sizes = media = errors = playing = 0;
}
