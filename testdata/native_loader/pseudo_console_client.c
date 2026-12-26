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

static void outside(void)
{
	const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
	const create_call create = (create_call)(void *)GetProcAddress(kernel, "CreatePseudoConsole");
	const resize_call resize = (resize_call)(void *)GetProcAddress(kernel, "ResizePseudoConsole");
	const close_call finish = (close_call)(void *)GetProcAddress(kernel, "ClosePseudoConsole");
	HANDLE keys, keys_end, screen, screen_end;
	void *console = NULL;
	if (!create || !resize || !finish) {
		note("no pseudo consoles\n");
		return;
	}
	CreatePipe(&keys_end, &keys, NULL, 0);
	CreatePipe(&screen, &screen_end, NULL, 0);
	note("no size %x", create((COORD){0, 25}, keys_end, screen_end, 0, &console));
	note(" no place %x", create((COORD){80, 25}, keys_end, screen_end, 0, NULL));
	note(" no input %x\n", create((COORD){80, 25}, NULL, screen_end, 0, &console));
	note("made %x", create((COORD){91, 27}, keys_end, screen_end, 0, &console));
	note(" %d\n", console != NULL);
	CloseHandle(keys_end);
	CloseHandle(screen_end);
	const HANDLE reader = CreateThread(NULL, 0, read_all, screen, 0, NULL);

	static BYTE room[256];
	SIZE_T size = sizeof room;
	STARTUPINFOEXW startup = {.StartupInfo = {.cb = sizeof startup}, .lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)room};
	PROCESS_INFORMATION process = {0};
	WCHAR program[MAX_PATH], line[MAX_PATH + 16];
	InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
	note("attribute %d", UpdateProcThreadAttribute(startup.lpAttributeList, 0, 0x20016, console, sizeof console, NULL, NULL));
	GetModuleFileNameW(NULL, program, MAX_PATH);
	wsprintfW(line, L"\"%s\" inside", program);
	/* Without this the one started would write where this one does when that is no console. */
	startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	note(" started %d\n", CreateProcessW(NULL, line, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &startup.StartupInfo, &process));
	note("first size %d", shows("size0:91x27:1."));
	type(keys, "hello\r");
	note(" typed %d", shows("typed0<hello>"));
	note(" second %d\n", shows("size1:91x27:1."));
	note("resized %x", resize(console, (COORD){60, 20}));
	note(" wrong %x", resize(console, (COORD){0, 20}));
	type(keys, "again\r");
	note(" typed %d", shows("typed1<again>"));
	note(" size %d\n", shows("size2:60x20:1."));
	type(keys, "\r");
	DWORD code = 0;
	WaitForSingleObject(process.hProcess, 10000);
	GetExitCodeProcess(process.hProcess, &code);
	note("ended %u typed %d", code, shows("typed2<>"));
	note(" open %d\n", !shown_ended);
	finish(console);
	note("closed %u", WaitForSingleObject(reader, 10000));
	note(" ended %d\n", shown_ended);
	CloseHandle(process.hProcess);
	CloseHandle(process.hThread);
	CloseHandle(reader);
	CloseHandle(keys);
	CloseHandle(screen);
}

int raven_entry(void)
{
	const WCHAR *const line = GetCommandLineW();
	const int length = lstrlenW(line);
	if (length > 6 && !lstrcmpW(line + length - 6, L"inside"))
		ExitProcess((UINT)inside());
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	outside();
	measured_end();
	return 0;
}
