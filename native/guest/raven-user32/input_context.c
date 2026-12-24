/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "input_private.h"

#define CONTEXT_MARK 0x434d4952
#define PIECE_MARK 0x434d4350

/* A block of memory of a context, behind an HIMCC. */
typedef struct {
	DWORD mark, size;
	LONG locks;
	DWORD unused;
	BYTE bytes[1];
} piece;

CRITICAL_SECTION input_lock;
BOOL host_has_input;
static context *contexts;
static DWORD input_slot;

BOOL input_start(void)
{
	InitializeCriticalSection(&input_lock);
	if ((input_slot = TlsAlloc()) == TLS_OUT_OF_INDEXES)
		return FALSE;
	host_has_input = RavenInputMethodOpen(input_translate, input_fallback);
	return TRUE;
}

thread_input *this_input(BOOL make)
{
	thread_input *self = TlsGetValue(input_slot);
	if (!self && make && (self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self)))
		TlsSetValue(input_slot, self);
	return self;
}

/* pieces of memory */

HIMCC WINAPI ImmCreateIMCC(DWORD size)
{
	piece *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(piece, bytes) + max(size, sizeof(DWORD)));
	if (!self)
		return NULL;
	self->mark = PIECE_MARK;
	self->size = size;
	return (HIMCC)self;
}

static piece *piece_of(HIMCC given)
{
	piece *const self = (piece *)given;
	return self && self->mark == PIECE_MARK ? self : NULL;
}

HIMCC WINAPI ImmDestroyIMCC(HIMCC given)
{
	piece *const self = piece_of(given);
	if (!self)
		return given;
	self->mark = 0;
	HeapFree(GetProcessHeap(), 0, self);
	return NULL;
}

LPVOID WINAPI ImmLockIMCC(HIMCC given)
{
	piece *const self = piece_of(given);
	return self ? InterlockedIncrement(&self->locks), self->bytes : NULL;
}

BOOL WINAPI ImmUnlockIMCC(HIMCC given)
{
	piece *const self = piece_of(given);
	return self && self->locks && InterlockedDecrement(&self->locks);
}

DWORD WINAPI ImmGetIMCCLockCount(HIMCC given)
{
	const piece *const self = piece_of(given);
	return self ? self->locks : 0;
}

DWORD WINAPI ImmGetIMCCSize(HIMCC given)
{
	const piece *const self = piece_of(given);
	return self ? self->size : 0;
}
