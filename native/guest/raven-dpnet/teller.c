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
