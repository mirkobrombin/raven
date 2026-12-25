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
