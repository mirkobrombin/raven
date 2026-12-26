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

/* Calls a function by name; the kind says how to show what comes back: i for a number, p for a pointer, v for nothing. The buffer holds x, or what
 * is given to start with. */
static UINT_PTR ask(char kind, const char *start, const char *name, UINT_PTR a, UINT_PTR b, UINT_PTR c, UINT_PTR d, UINT_PTR e, UINT_PTR f)
{
	const any function = (any)GetProcAddress(runtime, name);
	static UINT_PTR result;
	char shown[500], value[40] = "";
	int at;
	if (!function) {
		note("%s absent\n", name);
		return 0;
	}
	for (at = 0; at < (int)sizeof buffer - 1; ++at)
		buffer[at] = 'x';
	for (at = 0; start && (at == 0 || start[at - 1]); ++at)
		buffer[at] = start[at];
	*error_place() = 777;
	fired = 0;
	faulted = 0;
	result = 0;
#ifdef __i386__
	handlers = __readfsdword(0);
#endif
	RtlCaptureContext(&back);
	if (!faulted) {
		guarded = 1;
		result = function(a, b, c, d, e, f);
		guarded = 0;
	}
	/* No call but the one meant for it leaves the unit of floating point numbers set otherwise. */
	unsigned short control;
	static unsigned short control_before = 0;
	__asm__ volatile("fnstcw %0" : "=m"(control));
	if (control_before && control != control_before && lstrcmpA(name, "_controlfp_s"))
		note("control %x\n", control);
	control_before = control;
	if (kind == 'i')
		wsprintfA(value, "%d", (int)result);
	else if (kind == 'p')
		lstrcpyA(value, !result ? "null" : result - (UINT_PTR)buffer < sizeof buffer ? "in" : "out");
	if (kind == 'p' && result - (UINT_PTR)buffer < sizeof buffer)
		wsprintfA(value + lstrlenA(value), "+%d", (int)(result - (UINT_PTR)buffer));
	show_buffer(shown);
	at = *error_place();
	note("%s %s%s errno %d fired %d [%s]\n", name, faulted ? "fault " : "", value, at, older ? 0 : fired, shown);
	return result;
}

#define V(x) ((UINT_PTR)(x))
#define SIX(a, b, c, d, e, f, ...) V(a), V(b), V(c), V(d), V(e), V(f)
#define I(name, ...) ask('i', NULL, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define P(name, ...) ask('p', NULL, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define IS(start, name, ...) ask('i', start, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define PS(start, name, ...) ask('p', start, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define N(name, ...) ask('v', NULL, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define NS(start, name, ...) ask('v', start, name, SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define TEXT_OF(p) ((p) ? (const char *)(p) : "(null)")
