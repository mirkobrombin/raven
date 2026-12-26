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

static void show_heap(const heap_calls *heap)
{
	static const UINT kinds[] = {0, GMEM_ZEROINIT, GMEM_MOVEABLE, GMEM_MOVEABLE | GMEM_DISCARDABLE, GMEM_MOVEABLE | GMEM_SHARE, GMEM_MOVEABLE | GMEM_NOTIFY};
	note("-- %s\n", heap->name);
	for (int kind = 0; kind < ARRAYSIZE(kinds); ++kind) {
		HGLOBAL block = heap->allocate(kinds[kind], 20);
		note("kind %x", kinds[kind]);
		show_state(heap, "new", block);
		unlock(heap, block);
		lock(heap, block);
		lock(heap, block);
		unlock(heap, block);
		unlock(heap, block);
		unlock(heap, block);
		lock(heap, block);
		note(" its own handle %d\n", heap->handle(heap->lock(block)) == block);
		/* Emptied, filled again and changed, first while it is locked. */
		block = resize(heap, block, 0, GMEM_MOVEABLE);
		show_state(heap, "emptied", block);
		if (heap->size(block)) {
			unlock(heap, block);
			unlock(heap, block);
			block = resize(heap, block, 0, GMEM_MOVEABLE);
			show_state(heap, "emptied", block);
		}
		lock(heap, block);
		unlock(heap, block);
		block = resize(heap, block, 30, GMEM_MOVEABLE | GMEM_ZEROINIT);
		show_state(heap, "filled", block);
		block = resize(heap, block, 0, GMEM_MODIFY | GMEM_DISCARDABLE | GMEM_MOVEABLE);
		show_state(heap, "discardable", block);
		block = resize(heap, block, 0, GMEM_MODIFY);
		show_state(heap, "fixed", block);
		block = resize(heap, block, 0, GMEM_MODIFY | GMEM_MOVEABLE);
		show_state(heap, "movable", block);
		SetLastError(0xdeadbeef);
		const HGLOBAL left = heap->release(block);
		note(" free %d", left == NULL);
		note(" %lu\n", error());
	}
	for (UINT flags = 0; flags < 3; flags += 2) {
		HGLOBAL block = heap->allocate(flags, 0);
		note("nothing %x", flags);
		show_state(heap, "new", block);
		lock(heap, block);
		unlock(heap, block);
		heap->release(block);
	}
	/* A locked block goes as well. */
	HGLOBAL block = heap->allocate(GMEM_MOVEABLE, 20);
	heap->lock(block);
	SetLastError(0xdeadbeef);
	const HGLOBAL left = heap->release(block);
	note("free locked %d", left == NULL);
	note(" %lu\n", error());
	/* More often than the count can tell. */
	block = heap->allocate(GMEM_MOVEABLE, 20);
	for (int times = 0; times < 300; ++times)
		heap->lock(block);
	note("often %x", heap->flags(block));
	int times = 0;
	while (times < 400 && heap->unlock(block))
		++times;
	note(" unlocked %d\n", times);
	heap->release(block);
}

void raven_entry(void)
{
	static const heap_calls global = {"global", GlobalAlloc, GlobalLock, GlobalUnlock, GlobalFlags, GlobalSize, GlobalHandle, GlobalReAlloc, GlobalFree},
		local = {"local", LocalAlloc, LocalLock, LocalUnlock, LocalFlags, LocalSize, LocalHandle, LocalReAlloc, LocalFree};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	show_heap(&global);
	show_heap(&local);
	measured_end();
}
