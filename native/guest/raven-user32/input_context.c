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

HIMCC WINAPI ImmReSizeIMCC(HIMCC given, DWORD size)
{
	piece *self = piece_of(given);
	if (!self || !(self = HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, self, FIELD_OFFSET(piece, bytes) + max(size, sizeof(DWORD)))))
		return NULL;
	self->size = size;
	return (HIMCC)self;
}

/* contexts */

context *context_of(HIMC given)
{
	context *self;
	EnterCriticalSection(&input_lock);
	for (self = contexts; self && self != (context *)given; self = self->next)
		;
	LeaveCriticalSection(&input_lock);
	return self;
}

static context *new_context(DWORD default_of)
{
	context *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	int index;
	if (!self)
		return NULL;
	self->mark = CONTEXT_MARK;
	self->default_of = default_of;
	self->open.open = host_has_input;
	for (index = 0; index < 4; ++index)
		self->open.candidates[index].dwIndex = (DWORD)-1;
	self->open.text = ImmCreateIMCC(sizeof(composed_text));
	self->open.candidate_lists = ImmCreateIMCC(sizeof(CANDIDATELIST));
	self->open.guide = ImmCreateIMCC(8 * sizeof(DWORD));
	self->open.own = ImmCreateIMCC(sizeof(DWORD));
	self->open.messages = ImmCreateIMCC(sizeof(made_message));
	EnterCriticalSection(&input_lock);
	self->next = contexts;
	contexts = self;
	LeaveCriticalSection(&input_lock);
	return self;
}

static void drop_context(context *self)
{
	context **link;
	EnterCriticalSection(&input_lock);
	for (link = &contexts; *link && *link != self; link = &(*link)->next)
		;
	if (*link)
		*link = self->next;
	LeaveCriticalSection(&input_lock);
	ImmDestroyIMCC(self->open.text);
	ImmDestroyIMCC(self->open.candidate_lists);
	ImmDestroyIMCC(self->open.guide);
	ImmDestroyIMCC(self->open.own);
	ImmDestroyIMCC(self->open.messages);
	HeapFree(GetProcessHeap(), 0, self);
}

static context *default_context(DWORD thread)
{
	context *self;
	EnterCriticalSection(&input_lock);
	for (self = contexts; self && self->default_of != thread; self = self->next)
		;
	if (!self)
		self = new_context(thread);
	LeaveCriticalSection(&input_lock);
	return self;
}

void input_thread_end(void)
{
	thread_input *const mine = TlsGetValue(input_slot);
	const DWORD thread = GetCurrentThreadId();
	context *self;
	EnterCriticalSection(&input_lock);
	for (self = contexts; self && self->default_of != thread; self = self->next)
		;
	LeaveCriticalSection(&input_lock);
	if (self)
		drop_context(self);
	HeapFree(GetProcessHeap(), 0, mine);
	TlsSetValue(input_slot, NULL);
}

HIMC WINAPI ImmCreateContext(void) { return (HIMC)new_context(0); }
