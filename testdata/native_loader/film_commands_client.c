/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * A film played by the commands of the Media Control Interface, as games of the nineties and programs with a video window do: a file made here,
 * opened by its type and by its name, in a window of its own and in one of the program. */
#include <windows.h>
#include <mmsystem.h>
#include <digitalv.h>
#include <vfw.h>
#include "made_film.h"
#include "measured_lines.h"
#include "film_commands_answers.inc"

static HWND stage;
static int told;

static LRESULT WINAPI procedure(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (message == MM_MCINOTIFY) {
		told = (int)wide;
		return 0;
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

static WCHAR answer[300];
static MCIERROR run(const WCHAR *command)
{
	answer[0] = 0;
	return mciSendStringW(command, answer, ARRAYSIZE(answer), stage);
}

static void tell(const WCHAR *command)
{
	const MCIERROR result = run(command);
	note("%S: %d [%S]\n", command, (int)result, answer);
}

static void commands(const WCHAR *type)
{
	WCHAR text[100];
	wsprintfW(text, L"open film.avi type %s alias film", type);
	tell(text);
	static const WCHAR *const questions[] = {L"status film mode", L"status film length", L"status film position", L"status film time format", L"status film ready", L"status film media present",
		L"status film number of tracks", L"status film current track", L"status film start position", L"status film nominal frame rate", L"status film frame rate", L"status film speed", L"status film audio", L"status film video",
		L"status film volume", L"status film forward", L"status film seek exactly", L"status film visible", L"status film window visible", L"status film window minimized", L"status film window maximized", L"status film bitsperpel",
		L"status film brightness", L"status film monitor", L"status film file format", L"status film file mode", L"status film pause mode", L"status film audio source", L"status film audio stream", L"status film video stream",
		L"status film unsaved", L"status film smpte", L"status film track 1", L"status film length track 1", L"status film position track 1", L"status film length track 2", L"status film nothing",
		L"capability film can play", L"capability film can record", L"capability film can save", L"capability film can eject", L"capability film has audio", L"capability film has video",
		L"capability film uses files", L"capability film compound device", L"capability film device type", L"capability film can stretch", L"capability film can freeze", L"capability film can lock", L"capability film can reverse",
		L"capability film can test", L"capability film has still", L"capability film palettes", L"capability film windows", L"capability film can str in", L"capability film maximum play rate", L"capability film minimum play rate",
		L"info film product", L"info film file", L"info film version", L"info film window text", L"info film usage", L"where film source", L"where film destination", L"where film window", L"where film frame", L"where film video",
		L"where film source max", L"where film destination max", L"where film window max", L"where film"};
	for (int index = 0; index < (int)ARRAYSIZE(questions); ++index)
		tell(questions[index]);
	/* Positions, by the frame and by the time. */
	tell(L"set film time format frames");
	tell(L"status film length");
	tell(L"seek film to 5");
	tell(L"status film position");
	tell(L"step film by 2");
	tell(L"status film position");
	tell(L"step film reverse");
	tell(L"step film by -3");
	tell(L"status film position");
	tell(L"seek film to 99");
	tell(L"seek film to end");
	tell(L"status film position");
	tell(L"step film");
	tell(L"seek film to start");
	tell(L"step film reverse");
	tell(L"set film time format ms");
	tell(L"seek film to 1000 wait");
	tell(L"status film position");
	tell(L"seek film to 1234 wait");
	tell(L"status film position");
	tell(L"set film time format hms");
	tell(L"set film time format tmsf");
	tell(L"set film time format samples");
	tell(L"status film time format");
	tell(L"set film time format milliseconds");
	/* What else can be set. */
	static const WCHAR *const settings[] = {L"set film speed 2000", L"status film speed", L"set film speed 1000", L"set film speed 0", L"set film speed 1000", L"set film seek exactly off", L"status film seek exactly", L"set film seek exactly on",
		L"set film audio all off", L"status film audio", L"set film audio all on", L"set film video off", L"status film video", L"set film video on", L"set film door open", L"set film file format avi",
		L"setaudio film volume to 500", L"status film volume", L"setaudio film left volume to 300", L"setaudio film off", L"setaudio film on", L"setvideo film off", L"setvideo film on", L"setvideo film brightness to 500", L"cue film", L"cue film output",
		L"cue film input", L"cue film to 3", L"realize film normal", L"realize film background", L"update film", L"freeze film", L"unfreeze film", L"record film", L"save film x.avi", L"copy film", L"cut film", L"undo film", L"load film film.avi", L"configure film",
		L"signal film at 5", L"signal film cancel", L"monitor film input", L"escape film x", L"spin film up", L"break film on 27", L"list film audio stream", L"resume film", L"pause film", L"status film mode", L"stop film",
		L"put film source at 0 0 16 12", L"where film source", L"put film source", L"where film source", L"put film destination at 4 4 64 48", L"where film destination", L"put film destination", L"where film destination",
		L"put film window at 10 20 300 200", L"put film window client at 10 20 200 100", L"where film destination", L"put film destination at 1 2 3", L"put film frame at 0 0 5 5", L"put film video", L"window film text \"A title\"",
		L"info film window text", L"window film state show", L"status film window visible", L"window film state hide", L"status film window visible", L"window film state minimize", L"window film state nothing", L"window film state restore", L"window film state hide",
		L"window film handle default", L"window film"};
	for (int index = 0; index < (int)ARRAYSIZE(settings); ++index)
		tell(settings[index]);
	/* A window of the program. */
	WCHAR command[100];
	SetWindowPos(stage, NULL, 50, 50, 200, 160, SWP_NOZORDER | SWP_SHOWWINDOW);
	wsprintfW(command, L"window film handle %d", (int)(INT_PTR)stage);
	note("own window %d", (int)run(command));
	note(" handle %d", (int)run(L"status film window handle"));
	wsprintfW(command, L"%d", (int)(INT_PTR)stage);
	note(" same %d\n", !lstrcmpW(command, answer));
	tell(L"where film destination");
	tell(L"put film destination at 10 10 100 80");
	tell(L"where film destination");
	tell(L"seek film to start wait");
	tell(L"update film");
	turn(300);
	HDC screen = GetDC(stage);
	const COLORREF first = GetPixel(screen, 60, 50), outside = GetPixel(screen, 5, 5);
	note("shown %d %d %d outside %x\n", GetRValue(first) > 180, GetGValue(first) < 20, GetBValue(first) < 20, outside);
	/* Playing, and what a program is told. */
	told = 0;
	tell(L"play film from 1000 to 1500 notify");
	tell(L"status film mode");
	turn(1500);
	note("told %d", told);
	const COLORREF last = GetPixel(screen, 60, 50);
	note(" shown %d %d\n", GetRValue(last) > 180, GetGValue(last) > 120);
	tell(L"status film mode");
	tell(L"status film position");
	told = 0;
	DWORD before = GetTickCount();
	tell(L"play film from 0 to 700 wait");
	DWORD taken = GetTickCount() - before;
	note("took %d\n", taken > 400 && taken < 2500);
	tell(L"play film from 0 notify");
	turn(300);
	tell(L"pause film");
	tell(L"status film mode");
	tell(L"resume film");
	tell(L"status film mode");
	told = 0;
	tell(L"stop film");
	turn(100);
	note("told %d\n", told);
	tell(L"status film mode");
	tell(L"play film from 0 repeat");
	turn(300);
	tell(L"status film mode");
	tell(L"stop film");
	tell(L"play film from 1000 to 500");
	tell(L"play film from 0 to 99999");
	tell(L"stop film");
	tell(L"play film reverse");
	tell(L"stop film");
	/* The structures of the commands. */
	const MCIDEVICEID id = mciGetDeviceIDW(L"film");
	MCI_DGV_STATUS_PARMSW status = {0};
	status.dwItem = MCI_DGV_STATUS_HWND;
	note("handle %d", (int)mciSendCommandW(id, MCI_STATUS, MCI_STATUS_ITEM, (DWORD_PTR)&status));
	note(" %d\n", (HWND)status.dwReturn == stage);
	MCI_DGV_RECT_PARMS rect = {0};
	note("where %x", (int)mciSendCommandW(id, MCI_WHERE, MCI_DGV_WHERE_SOURCE, (DWORD_PTR)&rect));
	note(" %d %d %d %d\n", rect.rc.left, rect.rc.top, rect.rc.right, rect.rc.bottom);
	MCI_GETDEVCAPS_PARMS caps = {0, 0, MCI_GETDEVCAPS_DEVICE_TYPE};
	note("type %d", (int)mciSendCommandW(id, MCI_GETDEVCAPS, MCI_GETDEVCAPS_ITEM, (DWORD_PTR)&caps));
	note(" %d\n", caps.dwReturn);
	tell(L"close film");
	tell(L"status film mode");
	/* In a window of its own, whose place and parent the program chooses. */
	ReleaseDC(stage, screen);
	wsprintfW(command, L"open film.avi type %s alias film parent %d style child", type, (int)(INT_PTR)stage);
	note("child %d", (int)run(command));
	note(" handle %d", (int)run(L"status film window handle"));
	HWND own = (HWND)(INT_PTR)0;
	for (const WCHAR *at = answer; *at; ++at)
		own = (HWND)((INT_PTR)own * 10 + *at - L'0');
	RECT place;
	GetWindowRect(own, &place);
	note(" parent %d style %x", GetParent(own) == stage, GetWindowLongW(own, GWL_STYLE));
	note(" size %d %d visible %d\n", place.right - place.left, place.bottom - place.top, IsWindowVisible(own));
	tell(L"play film from 0");
	turn(200);
	note("visible %d\n", IsWindowVisible(own));
	tell(L"close film");
	turn(50);
	note("gone %d\n", !IsWindow(own));
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	WNDCLASSW about = {0, procedure, 0, 0, GetModuleHandleW(NULL), NULL, NULL, GetStockObject(WHITE_BRUSH), NULL, L"Raven stage"};
	RegisterClassW(&about);
	stage = CreateWindowW(L"Raven stage", L"stage", WS_POPUP, 0, 0, 200, 160, NULL, NULL, about.hInstance, NULL);
	WCHAR folder[MAX_PATH];
	GetTempPathW(MAX_PATH, folder);
	SetCurrentDirectoryW(folder);
	AVIFileInit();
	note("made %d\n", make_film(L"film.avi", 32, 24, 20));
	AVIFileExit();
	commands(L"avivideo");
	commands(L"mpegvideo");
	/* By its name alone, and by a command that opens it for itself. */
	tell(L"open film.avi");
	tell(L"sysinfo avivideo quantity open");
	tell(L"close film.avi");
	tell(L"open avivideo!film.avi alias b");
	tell(L"capability b device type");
	tell(L"close b");
	tell(L"open nothing.avi type avivideo alias c");
	tell(L"open nothing.avi type mpegvideo alias c");
	tell(L"play film.avi from 15 wait");
	tell(L"capability avivideo has video");
	tell(L"capability mpegvideo device type");
	tell(L"sysinfo all quantity");
	tell(L"sysinfo all name 1");
	tell(L"sysinfo all name 2");
	DeleteFileW(L"film.avi");
	measured_end();
	return 0;
}
