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

static void film(void)
{
	const DWORD quiet = MCIWNDF_NOERRORDLG | MCIWNDF_NOTIFYALL;
	HWND window = MCIWndCreateW(stage, NULL, quiet | MCIWNDF_SHOWALL, L"film.avi");
	WCHAR text[200];
	turn(100);
	counts("opened");
	GetWindowTextW(window, text, ARRAYSIZE(text));
	note("title [%S]\n", text);
	sides("film", window);
	EnumChildWindows(window, child, (LPARAM)window);
	state(window);
	/* Going about in it. */
	ask(window, "format", MCIWNDM_SETTIMEFORMATW, 0, (LPARAM)L"frames");
	ask(window, "length", MCIWNDM_GETLENGTH, 0, 0);
	ask(window, "seek", MCI_SEEK, 0, 5);
	ask(window, "position", MCIWNDM_GETPOSITIONW, 0, 0);
	ask(window, "seek start", MCI_SEEK, 0, MCIWND_START);
	ask(window, "seek end", MCI_SEEK, 0, MCIWND_END);
	ask(window, "position", MCIWNDM_GETPOSITIONW, 0, 0);
	ask(window, "seek far", MCI_SEEK, 0, 500);
	ask(window, "step", MCI_STEP, 0, -4);
	ask(window, "position", MCIWNDM_GETPOSITIONW, 0, 0);
	ask(window, "wrong format", MCIWNDM_SETTIMEFORMATW, 0, (LPARAM)L"tmsf");
	ask(window, "format", MCIWNDM_SETTIMEFORMATW, 0, (LPARAM)L"ms");
	/* Its size, and that of the picture. */
	turn(20);
	counts("before zoom");
	ask(window, "zoom", MCIWNDM_SETZOOM, 0, 200);
	sides("twice", window);
	EnumChildWindows(window, child, (LPARAM)window);
	state(window);
	ask(window, "zoom", MCIWNDM_SETZOOM, 0, 50);
	sides("half", window);
	ask(window, "zoom", MCIWNDM_SETZOOM, 0, 100);
	sides("one", window);
	turn(20);
	counts("zoomed");
	RECT place = {0, 0, 32, 24};
	ask(window, "put source", MCIWNDM_PUT_SOURCE, 0, (LPARAM)&place);
	ask(window, "get source", MCIWNDM_GET_SOURCE, 0, (LPARAM)&place);
	note("source %d %d %d %d\n", place.left, place.top, place.right, place.bottom);
	SetRect(&place, 5, 6, 105, 86);
	ask(window, "put destination", MCIWNDM_PUT_DEST, 0, (LPARAM)&place);
	ask(window, "get destination", MCIWNDM_GET_DEST, 0, (LPARAM)&place);
	note("destination %d %d %d %d\n", place.left, place.top, place.right, place.bottom);
	sides("put", window);
	SetWindowPos(window, NULL, 0, 0, 220, 190, SWP_NOMOVE | SWP_NOZORDER);
	ask(window, "get destination", MCIWNDM_GET_DEST, 0, (LPARAM)&place);
	note("destination %d %d %d %d\n", place.left, place.top, place.right, place.bottom);
	EnumChildWindows(window, child, (LPARAM)window);
	turn(20);
	counts("sized");
	/* The rest of what can be set. */
	ask(window, "volume", MCIWNDM_SETVOLUME, 0, 500);
	ask(window, "volume", MCIWNDM_GETVOLUME, 0, 0);
	ask(window, "speed", MCIWNDM_SETSPEED, 0, 2000);
	ask(window, "speed", MCIWNDM_GETSPEED, 0, 0);
	ask(window, "speed", MCIWNDM_SETSPEED, 0, 1000);
	ask(window, "repeat", MCIWNDM_SETREPEAT, 0, TRUE);
	ask(window, "repeat", MCIWNDM_GETREPEAT, 0, 0);
	ask(window, "repeat", MCIWNDM_SETREPEAT, 0, FALSE);
	ask(window, "timers", MCIWNDM_SETTIMERS, 100, 300);
	ask(window, "active", MCIWNDM_GETACTIVETIMER, 0, 0);
	ask(window, "inactive", MCIWNDM_GETINACTIVETIMER, 0, 0);
	ask(window, "realize", MCIWNDM_REALIZE, 0, 0);
	ask(window, "validate", MCIWNDM_VALIDATEMEDIA, 0, 0);
	ask(window, "eject", MCIWNDM_EJECT, 0, 0);
	ask(window, "record", MCI_RECORD, 0, 0);
	ask(window, "save", MCI_SAVE, 0, (LPARAM)L"other.avi");
	ask(window, "configure", MCI_CONFIGURE, 0, 0);
	turn(20);
	counts("set");
	words(window, L"status length");
	words(window, L"status mode");
	words(window, L"nonsense");
	words(window, L"seek to 700");
	words(window, L"where source");
	state(window);
	turn(20);
	counts("words");
	/* Playing. */
	ask(window, "play from", MCIWNDM_PLAYFROM, 0, 1000);
	turn(300);
	note("telling while it plays %d %d\n", playing > 0, positions > 0);
	note("mode %d\n", (int)SendMessageW(window, MCIWNDM_GETMODEW, ARRAYSIZE(text), (LPARAM)text));
	ask(window, "pause", MCI_PAUSE, 0, 0);
	ask(window, "mode", MCIWNDM_GETMODEW, ARRAYSIZE(text), (LPARAM)text);
	note("[%S]\n", text);
	ask(window, "resume", MCI_RESUME, 0, 0);
	ask(window, "stop", MCI_STOP, 0, 0);
	ask(window, "mode", MCIWNDM_GETMODEW, ARRAYSIZE(text), (LPARAM)text);
	ask(window, "play to", MCIWNDM_PLAYTO, 0, 1500);
	ask(window, "play", MCI_PLAY, 0, 0);
	turn(3000);
	ask(window, "mode", MCIWNDM_GETMODEW, ARRAYSIZE(text), (LPARAM)text);
	ask(window, "position", MCIWNDM_GETPOSITIONW, 0, 0);
	ask(window, "play reverse", MCIWNDM_PLAYREVERSE, 0, 0);
	ask(window, "stop", MCI_STOP, 0, 0);
	ask(window, "home", MCI_SEEK, 0, MCIWND_START);
	turn(400);
	HDC screen = GetDC(window);
	const COLORREF first = GetPixel(screen, 60, 50);
	ReleaseDC(window, screen);
	note("shown %d", GetRValue(first) > 180);
	note(" %d", GetGValue(first) < 20);
	note(" %d", GetBValue(first) < 20);
	note("\n");
	positions = modes = 0;
	/* Styles that change. */
	note("styles %x\n", (UINT)SendMessageW(window, MCIWNDM_GETSTYLES, 0, 0));
	ask(window, "no bar", MCIWNDM_CHANGESTYLES, MCIWNDF_NOPLAYBAR, MCIWNDF_NOPLAYBAR);
	sides("no bar", window);
	EnumChildWindows(window, child, (LPARAM)window);
	ask(window, "no name", MCIWNDM_CHANGESTYLES, MCIWNDF_SHOWNAME | MCIWNDF_SHOWMODE, 0);
	GetWindowTextW(window, text, ARRAYSIZE(text));
	note("title [%S]\n", text);
	ask(window, "bar", MCIWNDM_CHANGESTYLES, MCIWNDF_NOPLAYBAR, 0);
	sides("bar", window);
	note("styles %x\n", (UINT)SendMessageW(window, MCIWNDM_GETSTYLES, 0, 0));
	/* Closed, open again, and what is not there. */
	turn(20);
	counts("before close");
	ask(window, "close", MCI_CLOSE, 0, 0);
	turn(20);
	counts("closed");
	sides("closed", window);
	state(window);
	ask(window, "play", MCI_PLAY, 0, 0);
	ask(window, "open", MCIWNDM_OPENA, 0, (LPARAM)"film.avi");
	ask(window, "open missing", MCIWNDM_OPENW, 0, (LPARAM)L"missing.avi");
	state(window);
	ask(window, "open", MCIWNDM_OPENW, 0, (LPARAM)L"film.avi");
	ask(window, "new", MCIWNDM_NEWW, 0, (LPARAM)L"waveaudio");
	state(window);
	turn(20);
	counts("new");
	DestroyWindow(window);
	turn(20);
	counts("gone");
	/* Without the changes of size it makes by itself, and without anything around it. */
	window = MCIWndCreateW(stage, NULL, quiet | WS_CHILD | WS_VISIBLE | MCIWNDF_NOPLAYBAR | MCIWNDF_NOAUTOSIZEWINDOW, L"film.avi");
	sides("bare", window);
	SetWindowPos(window, NULL, 0, 0, 150, 120, SWP_NOMOVE | SWP_NOZORDER);
	state(window);
	DestroyWindow(window);
	window = MCIWndCreateW(stage, NULL, quiet | WS_CHILD | WS_VISIBLE | MCIWNDF_NOAUTOSIZEMOVIE | MCIWNDF_SHOWNAME, L"film.avi");
	sides("fixed film", window);
	SetWindowPos(window, NULL, 0, 0, 150, 120, SWP_NOMOVE | SWP_NOZORDER);
	state(window);
	EnumChildWindows(window, child, (LPARAM)window);
	DestroyWindow(window);
	window = MCIWndCreateW(NULL, NULL, MCIWNDF_NOERRORDLG | MCIWNDF_SHOWNAME, L"film.avi");
	GetWindowTextW(window, text, ARRAYSIZE(text));
	note("alone %d", window != NULL);
	note(" style %x", (UINT)GetWindowLongW(window, GWL_STYLE));
	note(" title [%S", text);
	note("]\n");
	sides("alone", window);
	DestroyWindow(window);
}

/* Which windows can show a name at all, and what is left of the wish in the others. */
static void frames(void)
{
	static const struct { const char *name; DWORD style; } made[] = {{"plain", WS_CHILD}, {"border", WS_CHILD | WS_BORDER}, {"frame", WS_CHILD | WS_DLGFRAME},
		{"caption", WS_CHILD | WS_CAPTION}, {"thick", WS_CHILD | WS_THICKFRAME}, {"popup", WS_POPUP}, {"popup caption", WS_POPUP | WS_CAPTION}, {"default", 0}};
	for (int index = 0; index < (int)ARRAYSIZE(made); ++index)
		for (int with_film = 0; with_film < 2; ++with_film) {
			const HWND window = MCIWndCreateW(stage, NULL, MCIWNDF_NOERRORDLG | MCIWNDF_SHOWALL | made[index].style, with_film ? L"film.avi" : NULL);
			WCHAR text[200] = L"";
			GetWindowTextW(window, text, ARRAYSIZE(text));
			note("%s", made[index].name);
			note(" film %d", with_film);
			note(" style %x", (UINT)GetWindowLongW(window, GWL_STYLE));
			note(" title [%S", text);
			note("]");
			note(" told %x", (UINT)SendMessageW(window, MCIWNDM_GETSTYLES, 0, 0));
			SetWindowPos(window, NULL, 0, 0, 150, 120, SWP_NOMOVE | SWP_NOZORDER);
			note(" sized %x", (UINT)GetWindowLongW(window, GWL_STYLE));
			SendMessageW(window, MCIWNDM_CHANGESTYLES, MCIWNDF_SHOWALL, MCIWNDF_SHOWALL);
			GetWindowTextW(window, text, ARRAYSIZE(text));
			note(" asked again %x", (UINT)GetWindowLongW(window, GWL_STYLE));
			note(" [%S", text);
			note("] told %x\n", (UINT)SendMessageW(window, MCIWNDM_GETSTYLES, 0, 0));
			DestroyWindow(window);
		}
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	WNDCLASSW kind = {0};
	WCHAR folder[MAX_PATH];
	kind.lpfnWndProc = procedure;
	kind.lpszClassName = L"RavenStage";
	kind.hInstance = GetModuleHandleW(NULL);
	RegisterClassW(&kind);
	stage = CreateWindowExW(0, kind.lpszClassName, L"Stage", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 500, 420, NULL, NULL, kind.hInstance, NULL);
	GetTempPathW(MAX_PATH, folder);
	SetCurrentDirectoryW(folder);
	note("film %d\n", make_film(L"film.avi", 64, 48, 20));
	empty("empty", MCIWNDF_NOERRORDLG | MCIWNDF_NOTIFYALL, NULL);
	empty("nothing around", MCIWNDF_NOERRORDLG | MCIWNDF_NOTIFYALL | MCIWNDF_NOPLAYBAR | MCIWNDF_NOMENU, NULL);
	empty("missing", MCIWNDF_NOERRORDLG | MCIWNDF_NOTIFYALL, L"missing.avi");
	film();
	frames();
	DeleteFileW(L"film.avi");
	DestroyWindow(stage);
	measured_end();
	return 0;
}
