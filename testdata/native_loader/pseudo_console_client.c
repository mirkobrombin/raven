/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * A terminal in small: starts itself in a pseudo console, types to it, changes its size and reads what it shows. The text of a console
 * may come in any pieces and with any sequences between, so only the words the other side writes are looked for. */
#include <windows.h>
#include "measured_lines.h"
#include "pseudo_console_answers.inc"

typedef HRESULT (WINAPI *create_call)(COORD size, HANDLE input, HANDLE output, DWORD flags, void **console);
typedef HRESULT (WINAPI *resize_call)(void *console, COORD size);
typedef void (WINAPI *close_call)(void *console);

static char shown[65536];
static volatile LONG shown_length;
static volatile LONG shown_ended;

/* The side in the console: tells its size, and what it is typed. */
static int inside(void)
{
	const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE), input = GetStdHandle(STD_INPUT_HANDLE);
	CONSOLE_SCREEN_BUFFER_INFO info;
	char text[128];
	DWORD mode, done;
	for (int turn = 0; turn < 3; ++turn) {
		const BOOL known = GetConsoleScreenBufferInfo(output, &info);
		wsprintfA(text, "size%d:%dx%d:%d.\r\n", turn, known ? info.srWindow.Right - info.srWindow.Left + 1 : 0, known ? info.srWindow.Bottom - info.srWindow.Top + 1 : 0,
			GetConsoleMode(input, &mode));
		WriteFile(output, text, (DWORD)lstrlenA(text), &done, NULL);
		char line[32] = "";
		if (!ReadFile(input, line, sizeof line - 1, &done, NULL) || !done)
			return 3;
		line[done] = 0;
		for (char *at = line; *at; ++at)
			if (*at == '\r' || *at == '\n')
				*at = 0;
		wsprintfA(text, "typed%d<%s>\r\n", turn, line);
		WriteFile(output, text, (DWORD)lstrlenA(text), &done, NULL);
	}
	return 7;
}

static DWORD WINAPI read_all(void *from)
{
	DWORD done;
	while (shown_length < (LONG)sizeof shown - 1 && ReadFile(from, shown + shown_length, (DWORD)(sizeof shown - 1 - shown_length), &done, NULL) && done)
		InterlockedExchangeAdd(&shown_length, (LONG)done);
	shown_ended = 1;
	return 0;
}

static BOOL shows(const char *text)
{
	const int length = lstrlenA(text);
	for (int wait = 0; wait < 100; ++wait) {
		for (int at = 0; at + length <= shown_length; ++at)
			if (CompareStringA(LOCALE_INVARIANT, 0, shown + at, length, text, length) == CSTR_EQUAL)
				return TRUE;
		Sleep(100);
	}
	return FALSE;
}

static void type(HANDLE keys, const char *text)
{
	DWORD done;
	WriteFile(keys, text, (DWORD)lstrlenA(text), &done, NULL);
}
