/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the C runtimes of the system answer to arguments that make no sense or do not fit: what comes back, errno, whether the handler of
 * invalid parameters is called, and what is left in the caller's buffer. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "crt_refusals_answers.inc"
#endif

static HMODULE runtime;
static int *(__cdecl *error_place)(void);
/* The last byte stays zero, for a text that nothing ends. */
static char buffer[97];
static char other[96];
static int fired;
static CONTEXT back;
static BOOL older;
static volatile LONG guarded, faulted;
#ifdef __i386__
/* The list of a thread's exception handlers, which a function that is left half way has added to. */
static DWORD handlers;
#endif

static void __cdecl refused(const wchar_t *what, const wchar_t *function, const wchar_t *file, unsigned line, UINT_PTR reserved) { ++fired; }

static LONG WINAPI caught(EXCEPTION_POINTERS *given)
{
	if (!guarded || given->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
		return EXCEPTION_CONTINUE_SEARCH;
	guarded = 0;
	faulted = 1;
	*given->ContextRecord = back;
#ifdef __i386__
	__writefsdword(0, handlers);
#endif
	return EXCEPTION_CONTINUE_EXECUTION;
}

/* What the call changed in the buffer, up to the last changed byte. */
static void show_buffer(char *out)
{
	int last = -1, at, to = 0;
	for (at = 0; at < (int)sizeof buffer - 1; ++at)
		if (buffer[at] != 'x')
			last = at;
	for (at = 0; at <= last && to < 400; ++at) {
		if (buffer[at] > 32 && buffer[at] < 127)
			out[to++] = buffer[at];
		else
			to += wsprintfA(out + to, "\\%x", (BYTE)buffer[at]);
	}
	out[to] = 0;
}

typedef UINT_PTR (__cdecl *any)(UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR, UINT_PTR);
