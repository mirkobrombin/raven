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

static void state(HWND window)
{
	WCHAR text[300];
	static const struct { const char *name; UINT message; } numbers[] = {{"id", MCIWNDM_GETDEVICEID}, {"start", MCIWNDM_GETSTART}, {"length", MCIWNDM_GETLENGTH}, {"end", MCIWNDM_GETEND}, {"zoom", MCIWNDM_GETZOOM},
		{"volume", MCIWNDM_GETVOLUME}, {"speed", MCIWNDM_GETSPEED}, {"repeat", MCIWNDM_GETREPEAT}, {"active", MCIWNDM_GETACTIVETIMER}, {"inactive", MCIWNDM_GETINACTIVETIMER}, {"styles", MCIWNDM_GETSTYLES},
		{"play", MCIWNDM_CAN_PLAY}, {"window", MCIWNDM_CAN_WINDOW}, {"record", MCIWNDM_CAN_RECORD}, {"save", MCIWNDM_CAN_SAVE}, {"eject", MCIWNDM_CAN_EJECT}, {"config", MCIWNDM_CAN_CONFIG}, {"palette", MCIWNDM_PALETTEKICK}};
	for (int index = 0; index < (int)ARRAYSIZE(numbers); ++index)
		{
			note("%s", numbers[index].name);
			note(" %d", (int)SendMessageW(window, numbers[index].message, 0, 0));
			note(" ");
		}
	note("\n");
	static const struct { const char *name; UINT message; } texts[] = {{"position", MCIWNDM_GETPOSITIONW}, {"mode", MCIWNDM_GETMODEW}, {"format", MCIWNDM_GETTIMEFORMATW}, {"file", MCIWNDM_GETFILENAMEW}, {"device", MCIWNDM_GETDEVICEW}, {"error", MCIWNDM_GETERRORW}};
	for (int index = 0; index < (int)ARRAYSIZE(texts); ++index) {
		text[0] = L'?', text[1] = 0;
		note("%s", texts[index].name);
		note(" %d", (int)SendMessageW(window, texts[index].message, ARRAYSIZE(text), (LPARAM)text));
		/* The words for an error are Raven's own. */
		note(" [%S]\n", texts[index].message == MCIWNDM_GETERRORW && text[0] ? L"words" : text);
	}
	static const struct { const char *name; UINT message; } places[] = {{"source", MCIWNDM_GET_SOURCE}, {"destination", MCIWNDM_GET_DEST}};
	for (int index = 0; index < (int)ARRAYSIZE(places); ++index) {
		RECT place = {-1, -1, -1, -1};
		note("%s", places[index].name);
		note(" %d", (int)SendMessageW(window, places[index].message, 0, (LPARAM)&place));
		note(" %d %d %d %d\n", place.left, place.top, place.right, place.bottom);
	}
}

static void ask(HWND window, const char *name, UINT message, WPARAM wide, LPARAM lengthy)
{
	note("%s", name);
	note(": %d", (int)SendMessageW(window, message, wide, lengthy));
	note("\n");
}

static void words(HWND window, const WCHAR *command)
{
	WCHAR text[200] = L"?";
	note("%S", command);
	note(": %d", (int)SendMessageW(window, MCIWNDM_SENDSTRINGW, 0, (LPARAM)command));
	note(" %d", (int)SendMessageW(window, MCIWNDM_RETURNSTRINGW, ARRAYSIZE(text), (LPARAM)text));
	note(" [%S]\n", text);
}

static void empty(const char *what, DWORD style, const WCHAR *name)
{
	const HWND window = MCIWndCreateW(stage, NULL, style, name);
	note("%s", what);
	note(" made %d", window != NULL);
	note(" style %x", (UINT)GetWindowLongW(window, GWL_STYLE));
	note(" more %x", (UINT)GetWindowLongW(window, GWL_EXSTYLE));
	note(" id %d", GetDlgCtrlID(window));
	note("\n");
	sides(what, window);
	EnumChildWindows(window, child, (LPARAM)window);
	counts(what);
	state(window);
	counts(what);
	DestroyWindow(window);
}
