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
