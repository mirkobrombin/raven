/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Blocks of the global and the local heap: how often they are locked, what is told of them, and what changes their kind or empties them. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "memory_locks_answers.inc"
#endif

typedef struct {
	const char *name;
	HGLOBAL (WINAPI *allocate)(UINT, SIZE_T);
	LPVOID (WINAPI *lock)(HGLOBAL);
	BOOL (WINAPI *unlock)(HGLOBAL);
	UINT (WINAPI *flags)(HGLOBAL);
	SIZE_T (WINAPI *size)(HGLOBAL);
	HGLOBAL (WINAPI *handle)(LPCVOID);
	HGLOBAL (WINAPI *resize)(HGLOBAL, SIZE_T, UINT);
	HGLOBAL (WINAPI *release)(HGLOBAL);
} heap_calls;

static DWORD error(void)
{
	const DWORD code = GetLastError();
	SetLastError(0xdeadbeef);
	return code == 0xdeadbeef ? 1 : code;
}

static void show_state(const heap_calls *heap, const char *when, HGLOBAL block)
{
	SetLastError(0xdeadbeef);
	note(" %s", when);
	SetLastError(0xdeadbeef);
	const UINT flags = heap->flags(block);
	note(" flags %x", flags);
	SetLastError(0xdeadbeef);
	const SIZE_T size = heap->size(block);
	const DWORD code = error();
	note(" size %d %lu\n", (int)size, code);
}

static void lock(const heap_calls *heap, HGLOBAL block)
{
	SetLastError(0xdeadbeef);
	const LPVOID at = heap->lock(block);
	const DWORD code = error();
	note(" lock %d %lu", at != NULL, code);
	show_state(heap, "then", block);
}

static void unlock(const heap_calls *heap, HGLOBAL block)
{
	SetLastError(0xdeadbeef);
	const BOOL done = heap->unlock(block);
	const DWORD code = error();
	note(" unlock %d %lu", done, code);
	show_state(heap, "then", block);
}

static HGLOBAL resize(const heap_calls *heap, HGLOBAL block, SIZE_T size, UINT flags)
{
	SetLastError(0xdeadbeef);
	const HGLOBAL made = heap->resize(block, size, flags);
	const DWORD code = error();
	note(" resize %d", (int)size);
	note(" %x: %d", flags, made != NULL);
	note(" same %d %lu\n", made == block, code);
	return made ? made : block;
}
