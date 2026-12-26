/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The contexts that say how a program, a thread and a window take to scaling: which values are contexts, what they mean, and how the process
 * and each thread come by theirs. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "dpi_contexts_answers.inc"
#endif

typedef HANDLE context;
static BOOL (WINAPI *valid)(context);
static BOOL (WINAPI *equal)(context, context);
static int (WINAPI *awareness)(context);
static UINT (WINAPI *resolution)(context);
static context (WINAPI *set_thread)(context);
static context (WINAPI *get_thread)(void);
static BOOL (WINAPI *set_process)(context);
static context (WINAPI *window_context)(HWND);
static context (WINAPI *of_process)(HANDLE);
static UINT (WINAPI *of_system)(void);
static UINT (WINAPI *of_window)(HWND);
static BOOL (WINAPI *set_internal)(UINT);
static BOOL (WINAPI *get_internal)(HANDLE, UINT *);
static HRESULT (WINAPI *set_level)(int);
static HRESULT (WINAPI *get_level)(HANDLE, int *);

static UINT error(void)
{
	const DWORD code = GetLastError();
	SetLastError(0xdeadbeef);
	return code == 0xdeadbeef ? 1 : code;
}

static context value(LONG_PTR number) { return (context)number; }

static void show_state(void)
{
	note(" [thread %x", (UINT)(ULONG_PTR)get_thread());
	note(" process %x", (UINT)(ULONG_PTR)of_process(NULL));
	note(" %x", (UINT)(ULONG_PTR)of_process(GetCurrentProcess()));
	note(" aware %d", IsProcessDPIAware());
	UINT level = 77;
	note(" internal %d", get_internal(NULL, &level));
	note(" %d", level);
	int given = 77;
	note(" level %x", get_level(NULL, &given));
	note(" %d]", given);
}

/* The runs of numbers below 64K that are contexts, and the bits above them that may go with one. */
static void ranges(void)
{
	UINT begin = 0;
	BOOL inside = FALSE;
	note("contexts:");
	for (UINT number = 0; number <= 0x10000; ++number) {
		const BOOL now = number < 0x10000 && valid(value(number));
		if (now && !inside)
			begin = number;
		if (!now && inside && begin == number - 1 && (begin & 0xff) == 0x11) {
			/* A resolution that differs stands for its kind: only the first and the last are told. */
			if (begin < 0x400 || begin > 0xfc00)
				note(" %x", begin);
		} else if (!now && inside) {
			note(" %x", begin);
			note("-%x", number - 1);
		}
		inside = now;
	}
	note("\n");
	static const UINT bases[] = {0x6010, 0x6011, 0x7811, 0x12, 0x22, 0x9011};
	for (UINT index = 0; index < ARRAYSIZE(bases); ++index) {
		note("with %x:", bases[index]);
		for (UINT bit = 16; bit < 32; ++bit)
			note(" %d", valid(value((LONG_PTR)(INT)(bases[index] | 1u << bit))));
#ifdef _WIN64
		note("\n");
#else
		note("\n");
#endif
	}
}

static const LONG some[] = {0, -1, -2, -3, -4, -5, -6, 0x10, 0x11, 0x12, 0x13, 0x22, 0x32, 0x6010, 0x6011, 0x7811, 0x9011, 0x6012, 0x6022, 0x40006010, 0x20006010, 0x40006011, 0x40000012,
	(LONG)0x80006010, (LONG)0x80006011, (LONG)0x80000012, (LONG)0x80000022, (LONG)0xc0006010, (LONG)0x80000000};

static void meanings(void)
{
	for (UINT index = 0; index < ARRAYSIZE(some); ++index) {
		SetLastError(0xdeadbeef);
		note("context %x:", some[index]);
		note(" valid %d", valid(value(some[index])));
		note(" %d", error());
		note(" awareness %d", awareness(value(some[index])));
		note(" %d", error());
		note(" resolution %d", resolution(value(some[index])));
		note(" %d", error());
		note(" equal");
		for (UINT other = 0; other < ARRAYSIZE(some); ++other)
			note(" %d", equal(value(some[index]), value(some[other])));
		note(" %d\n", error());
	}
}

static DWORD WINAPI another(void *parameter)
{
	note(" in another thread %x", (UINT)(ULONG_PTR)get_thread());
	return 0;
}

static void in_thread(void)
{
	CloseHandle((WaitForSingleObject(CreateThread(NULL, 0, another, NULL, 0, NULL), INFINITE), NULL));
}

static void threads(void)
{
	for (UINT index = 0; index < ARRAYSIZE(some); ++index) {
		SetLastError(0xdeadbeef);
		note("thread to %x:", some[index]);
		note(" was %x", (UINT)(ULONG_PTR)set_thread(value(some[index])));
		note(" %d", error());
		note(" now %x", (UINT)(ULONG_PTR)get_thread());
		const HWND window = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
		const context mine = window_context(window);
		note(" window %x", (UINT)(ULONG_PTR)mine);
		note(" %d", of_window(window));
		const context before = set_thread(value(-3));
		note(" after another %x", (UINT)(ULONG_PTR)window_context(window));
		note(" was %x", (UINT)(ULONG_PTR)before);
		set_thread(before);
		DestroyWindow(window);
		in_thread();
		note("\n");
	}
	SetLastError(0xdeadbeef);
	note("no window %x", (UINT)(ULONG_PTR)window_context(NULL));
	note(" %d", error());
	note(" %x", (UINT)(ULONG_PTR)window_context(value(0x1234)));
	note(" %d", error());
	note(" %d", of_window(NULL));
	note(" %d", error());
	note(" desktop %x", (UINT)(ULONG_PTR)window_context(GetDesktopWindow()));
	note("\n");
}

/* The process chooses once; a program is started for each way of doing it. */
static void process_choice(int way)
{
	note("process %d:", way);
	SetLastError(0xdeadbeef);
	if (way & 1)
		set_thread(value(-3));
	switch (way >> 1) {
	case 0: note(" old %d", SetProcessDPIAware()); break;
	case 1: note(" level %x", set_level(0)); break;
	case 2: note(" level %x", set_level(1)); break;
	case 3: note(" level %x", set_level(2)); break;
	case 4: note(" level %x", set_level(3)); break;
	case 5: note(" internal %d", set_internal(2)); break;
	case 6: note(" internal %d", set_internal(7)); break;
	default: note(" context %x", some[(way >> 1) - 7]); note(" %d", set_process(value(some[(way >> 1) - 7]))); break;
	}
	note(" %d", error());
	show_state();
	note(" again %d", set_process(value(-4)));
	note(" %d", error());
	note(" %d", SetProcessDPIAware());
	note(" %d", error());
	note(" %x", set_level(2));
	note(" %d", error());
	show_state();
	in_thread();
	note("\n");
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	const HMODULE user = LoadLibraryA("user32.dll"), core = LoadLibraryA("shcore.dll");
#define FIND(name, from, symbol) name = (void *)GetProcAddress(from, symbol)
	FIND(valid, user, "IsValidDpiAwarenessContext");
	FIND(equal, user, "AreDpiAwarenessContextsEqual");
	FIND(awareness, user, "GetAwarenessFromDpiAwarenessContext");
	FIND(resolution, user, "GetDpiFromDpiAwarenessContext");
	FIND(set_thread, user, "SetThreadDpiAwarenessContext");
	FIND(get_thread, user, "GetThreadDpiAwarenessContext");
	FIND(set_process, user, "SetProcessDpiAwarenessContext");
	FIND(window_context, user, "GetWindowDpiAwarenessContext");
	FIND(of_process, user, "GetDpiAwarenessContextForProcess");
	FIND(of_system, user, "GetDpiForSystem");
	FIND(of_window, user, "GetDpiForWindow");
	FIND(set_internal, user, "SetProcessDpiAwarenessInternal");
	FIND(get_internal, user, "GetProcessDpiAwarenessInternal");
	FIND(set_level, core, "SetProcessDpiAwareness");
	FIND(get_level, core, "GetProcessDpiAwareness");
	const char *line = GetCommandLineA();
	const char *at = line + lstrlenA(line);
	while (at > line && at[-1] >= '0' && at[-1] <= '9')
		--at;
	if (*at && at > line && at[-1] == '=') {
		int way = 0;
		while (*at)
			way = way * 10 + (*at++ - '0');
		/* A child says its one line itself. */
		measured_line = 72 + way;
		process_choice(way);
		return measured_bad;
	}
	note("start");
	show_state();
	note(" system %d\n", of_system());
	ranges();
	meanings();
	threads();
	while (measured_line < 72)
		note("\n");
	for (int way = 0; way < 2 * (7 + (int)ARRAYSIZE(some)); ++way) {
		char command[600], file[400];
		GetModuleFileNameA(NULL, file, 400);
		wsprintfA(command, "\"%s\" way=%d", file, way);
		STARTUPINFOA start = {sizeof start};
		start.dwFlags = STARTF_USESTDHANDLES;
		start.hStdOutput = start.hStdError = GetStdHandle(STD_OUTPUT_HANDLE);
		PROCESS_INFORMATION child;
		DWORD bad = 1;
		if (CreateProcessA(NULL, command, NULL, NULL, TRUE, 0, NULL, NULL, &start, &child)) {
			WaitForSingleObject(child.hProcess, 20000);
			GetExitCodeProcess(child.hProcess, &bad);
			CloseHandle(child.hThread);
			CloseHandle(child.hProcess);
		}
		measured_bad += bad;
#ifndef SHOW_LINES
		++measured_line;
#endif
	}
	measured_end();
	return 0;
}
