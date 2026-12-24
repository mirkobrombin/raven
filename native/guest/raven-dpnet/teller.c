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

/* The contexts go into the message at the last moment: a handler before this one may have set them. */
static void fill_contexts(telling *one)
{
	void *const player = one->player ? one->player->context : NULL, *const group = one->group ? one->group->context : NULL;
	switch (one->kind) {
	case DPN_MSGID_ADD_PLAYER_TO_GROUP:
	case DPN_MSGID_REMOVE_PLAYER_FROM_GROUP:
		one->what.add.pvGroupContext = group;
		one->what.add.pvPlayerContext = player;
		break;
	case DPN_MSGID_CREATE_GROUP:
		one->what.new_group.pvGroupContext = group;
		one->what.new_group.pvOwnerContext = player;
		break;
	case DPN_MSGID_DESTROY_GROUP: one->what.group_gone.pvGroupContext = group; break;
	case DPN_MSGID_CREATE_PLAYER: one->what.new_player.pvPlayerContext = player; break;
	case DPN_MSGID_DESTROY_PLAYER: one->what.player_gone.pvPlayerContext = player; break;
	case DPN_MSGID_RECEIVE: one->what.receive.pvPlayerContext = player; break;
	case DPN_MSGID_HOST_MIGRATE: one->what.moved.pvPlayerContext = player; break;
	case DPN_MSGID_GROUP_INFO: one->what.info.pvGroupContext = group; break;
	case DPN_MSGID_PEER_INFO:
	case DPN_MSGID_CLIENT_INFO:
	case DPN_MSGID_SERVER_INFO: one->what.info.pvGroupContext = player; break;
	default: break;
	}
}

static void take_context(telling *one)
{
	if (one->kind == DPN_MSGID_CREATE_PLAYER)
		one->player->context = one->what.new_player.pvPlayerContext;
	else if (one->kind == DPN_MSGID_CREATE_GROUP)
		one->group->context = one->what.new_group.pvGroupContext;
}

BOOL tell_next(session *self)
{
	const DWORD thread = GetCurrentThreadId();
	HRESULT answer = DPN_OK;
	telling *one;
	BOOL dies;
	EnterCriticalSection(&self->lock);
	one = self->telling_thread && self->telling_thread != thread ? NULL : self->first;
	if (!one) {
		LeaveCriticalSection(&self->lock);
		return FALSE;
	}
	if (!(self->first = one->next))
		self->last = &self->first;
	self->telling_thread = thread;
	++self->depth;
	fill_contexts(one);
	LeaveCriticalSection(&self->lock);
	if (one->kind)
		answer = self->handler(self->user, one->kind, &one->what);
	EnterCriticalSection(&self->lock);
	take_context(one);
	if (one->after)
		one->after(self, one, answer);
	if (one->waits)
		SetEvent(one->waits);
	give_back(one->bytes);
	give_back(one);
	if (!--self->depth)
		self->telling_thread = 0;
	dies = self->dies && !self->depth;
	/* Another thread may have looked in vain meanwhile. */
	if (self->first)
		SetEvent(self->tells);
	LeaveCriticalSection(&self->lock);
	if (dies)
		free_session(self);
	return !dies;
}

/* The session may go away in a handler of its own, so the thread keeps what it looks at apart. */
typedef struct {
	session *self;
	HANDLE tells;
	BOOL ends;
} desk;

static DWORD WINAPI teller_thread(void *context)
{
	desk *const self = context;
	while (!self->ends)
		if (!pool_threads() || !tell_next(self->self))
			WaitForSingleObject(self->tells, INFINITE);
	CloseHandle(self->tells);
	give_back(self);
	return 0;
}

BOOL start_telling(session *self)
{
	desk *const made = make_room(sizeof *made);
	if (!made)
		return FALSE;
	made->self = self;
	self->last = &self->first;
	self->tells = made->tells = CreateEventW(NULL, FALSE, FALSE, NULL);
	self->teller = made->tells ? CreateThread(NULL, 0, teller_thread, made, 0, NULL) : NULL;
	if (!self->teller) {
		if (made->tells)
			CloseHandle(made->tells);
		give_back(made);
		return FALSE;
	}
	self->desk = made;
	add_to_pool(self);
	return TRUE;
}

void stop_telling(session *self)
{
	const HANDLE rings = CreateEventW(NULL, TRUE, FALSE, NULL);
	const BOOL inside = self->telling_thread == GetCurrentThreadId();
	telling *const last = new_telling(0, 0);
	/* Everything that is left is told first. */
	if (last && rings) {
		last->waits = rings;
		EnterCriticalSection(&self->lock);
		tell(self, last);
		LeaveCriticalSection(&self->lock);
		wait_for(self, rings);
	}
	if (rings)
		CloseHandle(rings);
	leave_pool(self);
	((desk *)self->desk)->ends = TRUE;
	SetEvent(self->tells);
	if (!inside)
		WaitForSingleObject(self->teller, INFINITE);
	CloseHandle(self->teller);
	self->teller = self->tells = NULL;
	self->desk = NULL;
}

void wait_for(session *self, HANDLE event)
{
	const BOOL hears = self->telling_thread == GetCurrentThreadId() || !pool_threads();
	if (!hears) {
		WaitForSingleObject(event, INFINITE);
		return;
	}
	/* The handler itself waits, so nobody else tells the program what the operation needs. */
	while (WaitForSingleObject(event, 0) == WAIT_TIMEOUT)
		if (!tell_next(self))
			WaitForSingleObject(event, 5);
}

/* ---- operations ---- */

operation *new_operation(session *self, deed_kind kind, void *context, BOOL waits)
{
	operation *const made = make_room(sizeof *made);
	if (!made)
		return NULL;
	if (waits && !(made->waits = CreateEventW(NULL, TRUE, FALSE, NULL))) {
		give_back(made);
		return NULL;
	}
	made->kind = kind;
	made->context = context;
	made->started = GetTickCount();
	if (!++self->last_handle || self->last_handle == INFINITE)
		self->last_handle = 1;
	made->handle = self->last_handle;
	made->next = self->operations;
	self->operations = made;
	return made;
}

operation *operation_of(session *self, DPNHANDLE handle)
{
	operation *one = self->operations;
	while (one && one->handle != handle)
		one = one->next;
	return one;
}

static void drop_operation(session *self, operation *gone)
{
	operation **link = &self->operations;
	while (*link && *link != gone)
		link = &(*link)->next;
	if (*link)
		*link = gone->next;
	if (gone->waits)
		CloseHandle(gone->waits);
	give_back(gone->buffers);
	give_back(gone);
}

static void after_sent(session *self, telling *one, HRESULT answer)
{
	(void)self, (void)answer;
	give_back(one->what.sent.pBuffers);
}

void end_operation(session *self, operation *what, HRESULT status)
{
	telling *one;
	what->status = status;
	if (what->waits) {
		/* Everything that came before is told first. */
		if ((one = new_telling(0, 0))) {
			one->waits = what->waits;
			tell(self, one);
		} else
			SetEvent(what->waits);
		return;
	}
	if (what->quiet) {
		drop_operation(self, what);
		return;
	}
	if (what->kind == DOES_SEND) {
		if ((one = new_telling(DPN_MSGID_SEND_COMPLETE, sizeof one->what.sent))) {
			one->what.sent.hAsyncOp = what->handle;
			one->what.sent.pvUserContext = what->context;
			one->what.sent.hResultCode = status;
			one->what.sent.dwSendTime = GetTickCount() - what->started;
			one->what.sent.dwFirstFrameRTT = what->rtt;
			one->what.sent.dwFirstFrameRetryCount = what->retries;
			one->what.sent.dwSendCompleteFlags = what->guaranteed ? DPNSENDCOMPLETE_GUARANTEED : 0;
			one->what.sent.pBuffers = what->buffers;
			one->what.sent.dwNumBuffers = what->buffer_count;
			one->after = after_sent;
			what->buffers = NULL;
		}
	} else if ((one = new_telling(DPN_MSGID_ASYNC_OP_COMPLETE, sizeof one->what.complete))) {
		one->what.complete.hAsyncOp = what->handle;
		one->what.complete.pvUserContext = what->context;
		one->what.complete.hResultCode = status;
	}
	tell(self, one);
	drop_operation(self, what);
}

HRESULT leave_operation(session *self, operation *what)
{
	HRESULT status;
	LeaveCriticalSection(&self->lock);
	if (!what)
		return DPNSUCCESS_PENDING;
	wait_for(self, what->waits);
	EnterCriticalSection(&self->lock);
	status = what->status;
	drop_operation(self, what);
	LeaveCriticalSection(&self->lock);
	return status;
}
