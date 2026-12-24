/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: what a program hears of its session, in order and one message at a time, and the operations that end with one. */
#include "session.h"

/* ---- threads that a program lends ---- */

static SRWLOCK pool_lock = SRWLOCK_INIT;
static session *pool_sessions;
static DWORD pool_count = 1;
static BOOL pool_exists;

static void add_to_pool(session *self)
{
	AcquireSRWLockExclusive(&pool_lock);
	self->next_session = pool_sessions;
	pool_sessions = self;
	ReleaseSRWLockExclusive(&pool_lock);
}

static void leave_pool(session *self)
{
	session **link;
	AcquireSRWLockExclusive(&pool_lock);
	for (link = &pool_sessions; *link; link = &(*link)->next_session)
		if (*link == self) {
			*link = self->next_session;
			break;
		}
	ReleaseSRWLockExclusive(&pool_lock);
}

static DWORD pool_threads(void) { return pool_count; }

/* A session of the list, held, or NULL behind its end. */
static session *session_at(DWORD index)
{
	session *found;
	AcquireSRWLockExclusive(&pool_lock);
	/* One whose last reference is gone is about to leave the list. */
	for (found = pool_sessions; found && (index || !found->references); found = found->next_session)
		index -= found->references != 0;
	if (found)
		InterlockedIncrement(&found->references);
	ReleaseSRWLockExclusive(&pool_lock);
	return found;
}

typedef struct {
	IDirectPlay8ThreadPool face;
	LONG references;
	BOOL ready;
} pool;

static pool *of(IDirectPlay8ThreadPool *face) { return CONTAINING_RECORD(face, pool, face); }

static HRESULT WINAPI pool_query(IDirectPlay8ThreadPool *face, REFIID iid, void **out)
{
	if (!out)
		return DPNERR_INVALIDPOINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IDirectPlay8ThreadPool) ? face : NULL;
	if (!*out)
		return DPNERR_NOINTERFACE;
	InterlockedIncrement(&of(face)->references);
	return DPN_OK;
}

static ULONG WINAPI pool_reference(IDirectPlay8ThreadPool *face) { return InterlockedIncrement(&of(face)->references); }

static ULONG WINAPI pool_release(IDirectPlay8ThreadPool *face)
{
	const ULONG left = InterlockedDecrement(&of(face)->references);
	if (!left) {
		IDirectPlay8ThreadPool_Close(face, 0);
		give_back(of(face));
	}
	return left;
}

static HRESULT WINAPI pool_initialize(IDirectPlay8ThreadPool *face, void *user, PFNDPNMESSAGEHANDLER handler, DWORD flags)
{
	HRESULT status = DPN_OK;
	(void)user, (void)flags;
	if (!handler)
		return DPNERR_INVALIDPARAM;
	AcquireSRWLockExclusive(&pool_lock);
	if (pool_exists)
		status = DPNERR_ALREADYINITIALIZED;
	else
		pool_exists = of(face)->ready = TRUE;
	ReleaseSRWLockExclusive(&pool_lock);
	return status;
}

static HRESULT WINAPI pool_close(IDirectPlay8ThreadPool *face, DWORD flags)
{
	HRESULT status = DPN_OK;
	(void)flags;
	AcquireSRWLockExclusive(&pool_lock);
	if (of(face)->ready) {
		of(face)->ready = pool_exists = FALSE;
		pool_count = 1;
	} else
		status = DPNERR_UNINITIALIZED;
	ReleaseSRWLockExclusive(&pool_lock);
	return status;
}

static HRESULT WINAPI pool_get_count(IDirectPlay8ThreadPool *face, DWORD processor, DWORD *out, DWORD flags)
{
	(void)processor, (void)flags;
	if (!out)
		return DPNERR_INVALIDPOINTER;
	*out = pool_count;
	return of(face)->ready ? DPN_OK : DPNERR_UNINITIALIZED;
}

/* Without threads of its own, a session is heard only where the program does the work. */
static HRESULT WINAPI pool_set_count(IDirectPlay8ThreadPool *face, DWORD processor, DWORD count, DWORD flags)
{
	session *one;
	(void)processor, (void)flags;
	if (!of(face)->ready)
		return DPNERR_UNINITIALIZED;
	AcquireSRWLockExclusive(&pool_lock);
	pool_count = count;
	for (one = pool_sessions; one; one = one->next_session)
		if (one->tells)
			SetEvent(one->tells);
	ReleaseSRWLockExclusive(&pool_lock);
	return DPN_OK;
}

static HRESULT WINAPI pool_work(IDirectPlay8ThreadPool *face, DWORD slice, DWORD flags)
{
	const DWORD began = GetTickCount();
	BOOL found = TRUE;
	session *one;
	DWORD index;
	(void)flags;
	if (!of(face)->ready)
		return DPNERR_UNINITIALIZED;
	if (pool_count)
		return DPNERR_NOTREADY;
	while (found)
		for (found = FALSE, index = 0; (one = session_at(index)); ++index) {
			const BOOL told = tell_next(one);
			session_release(one);
			found |= told;
			if (slice != INFINITE && GetTickCount() - began >= slice)
				return told || found ? DPNSUCCESS_PENDING : DPN_OK;
		}
	return DPN_OK;
}

static IDirectPlay8ThreadPoolVtbl pool_table = {pool_query, pool_reference, pool_release, pool_initialize, pool_close, pool_get_count, pool_set_count, pool_work};

HRESULT make_pool(REFIID iid, void **out)
{
	pool *const made = make_room(sizeof *made);
	HRESULT status;
	if (!made)
		return DPNERR_OUTOFMEMORY;
	made->face.lpVtbl = &pool_table;
	made->references = 1;
	status = pool_query(&made->face, iid, out);
	pool_release(&made->face);
	return status;
}

/* ---- messages ---- */

telling *new_telling(DWORD kind, DWORD size)
{
	telling *const made = make_room(sizeof *made);
	if (made) {
		made->kind = kind;
		*(DWORD *)&made->what = size;
	}
	return made;
}

void tell(session *self, telling *one)
{
	if (!one)
		return;
	*self->last = one;
	self->last = &one->next;
	SetEvent(self->tells);
}
