/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: shows samples when the presentation clock reaches their time. */
#include "paced.h"

/* How many samples wait or are asked for. */
enum { AHEAD = 4 };
/* How many samples are enough to start with. */
enum { PREROLLED = 2 };

typedef struct item {
	struct item *next;
	IMFSample *sample;
	/* The time it is due; a marker is due when the sample before it ends. */
	LONGLONG time;
	BOOL timed;
	BOOL marker;
	PROPVARIANT context;
} item;

struct paced {
	/* Called by the clock's timers and by the work queue. Its references are those of the whole. */
	IMFAsyncCallback face;
	LONG references;
	CRITICAL_SECTION lock;
	pace pace;
	IMFMediaEventQueue *events;
	IMFPresentationClock *clock;
	item *first, *last;
	UINT32 samples, asked;
	/* When the last sample added ends. */
	LONGLONG end;
	BOOL end_known;
	MFCLOCK_STATE state;
	BOOL prerolling, complete, ended;
	/* One thread goes through the queue; `again` tells it to look once more. */
	BOOL busy, again;
	DWORD runner;
	/* Set while nobody goes through the queue. */
	HANDLE idle;
};

static ULONG WINAPI face_reference(IMFAsyncCallback *self) { return (ULONG)InterlockedIncrement(&((paced *)self)->references); }

static ULONG WINAPI face_release(IMFAsyncCallback *face)
{
	paced *const self = (paced *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	if (self->idle)
		CloseHandle(self->idle);
	if (self->events)
		IMFMediaEventQueue_Release(self->events);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

static HRESULT WINAPI face_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFAsyncCallback) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	face_reference(self);
	return S_OK;
}

static HRESULT WINAPI face_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

/* ---- the queue ---- */

static void say(paced *self, MediaEventType type, HRESULT status, const PROPVARIANT *value)
{
	if (self->events)
		IMFMediaEventQueue_QueueEventParamVar(self->events, type, &GUID_NULL, status, value);
}

static item *take(paced *self)
{
	item *const taken = self->first;
	if (!(self->first = taken->next))
		self->last = NULL;
	if (!taken->marker)
		--self->samples;
	return taken;
}

static void free_item(item *old)
{
	if (old->sample)
		IMFSample_Release(old->sample);
	PropVariantClear(&old->context);
	LocalFree(old);
}

static void report(paced *self, item *marker, HRESULT status)
{
	say(self, MEStreamSinkMarker, status, &marker->context);
	free_item(marker);
}

static void drop_all(paced *self)
{
	while (self->first) {
		item *const old = take(self);
		if (old->marker)
			report(self, old, E_ABORT);
		else
			free_item(old);
	}
	self->complete = self->end_known = FALSE;
}

static void wake(paced *self) { MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &self->face, NULL); }

static void ask(paced *self)
{
	if (self->prerolling && (self->complete || self->samples >= PREROLLED)) {
		self->prerolling = FALSE;
		say(self, MEStreamSinkPrerolled, S_OK, NULL);
	}
	if (self->complete || (self->state != MFCLOCK_STATE_RUNNING && !self->prerolling))
		return;
	for (; self->asked + self->samples < AHEAD; ++self->asked)
		say(self, MEStreamSinkRequestSample, S_OK, NULL);
}

/* The time the clock shows, asked without the lock because the clock asks its own source with one held. FALSE when there is none. */
static BOOL time_now(paced *self, LONGLONG *now, IMFPresentationClock **clock)
{
	BOOL known;
	if ((*clock = self->clock))
		IMFPresentationClock_AddRef(*clock);
	LeaveCriticalSection(&self->lock);
	known = *clock && SUCCEEDED(IMFPresentationClock_GetTime(*clock, now));
	EnterCriticalSection(&self->lock);
	return known;
}

static void call_at(paced *self, IMFPresentationClock *clock, LONGLONG time)
{
	IMFTimer *timer;
	LeaveCriticalSection(&self->lock);
	if (SUCCEEDED(IMFPresentationClock_QueryInterface(clock, &IID_IMFTimer, (void **)&timer))) {
		IMFTimer_SetTimer(timer, 0, time, &self->face, NULL, NULL);
		IMFTimer_Release(timer);
	}
	EnterCriticalSection(&self->lock);
}

/* Calls the owner without the lock. */
static void tell(paced *self, void (*call)(void *owner))
{
	if (!call)
		return;
	LeaveCriticalSection(&self->lock);
	call(self->pace.owner);
	EnterCriticalSection(&self->lock);
}

/* Shows or reports the first item when it is due. FALSE when there is nothing more to do now. */
static BOOL advance(paced *self)
{
	IMFPresentationClock *clock = NULL;
	item *const head = self->first;
	LONGLONG now = 0;
	BOOL known, late;
	if (!head || self->state != MFCLOCK_STATE_RUNNING || self->ended)
		return FALSE;
	known = head->timed && !self->pace.ignores_clock && time_now(self, &now, &clock);
	/* The queue may have changed while the clock was asked. */
	if (head != self->first || self->state != MFCLOCK_STATE_RUNNING || self->ended) {
		if (clock)
			IMFPresentationClock_Release(clock);
		return !self->ended;
	}
	if (known && head->time > now) {
		const LONGLONG due = head->time;
		call_at(self, clock, due);
		IMFPresentationClock_Release(clock);
		return FALSE;
	}
	if (clock)
		IMFPresentationClock_Release(clock);
	take(self);
	if (head->marker) {
		report(self, head, S_OK);
		tell(self, self->pace.reached);
		return TRUE;
	}
	late = known && self->pace.skips && self->first && !self->first->marker && self->first->timed && self->first->time <= now;
	if (!late) {
		LeaveCriticalSection(&self->lock);
		self->pace.show(self->pace.owner, head->sample);
		EnterCriticalSection(&self->lock);
	}
	free_item(head);
	ask(self);
	tell(self, self->pace.left);
	return TRUE;
}

static HRESULT WINAPI face_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	paced *const self = (paced *)face;
	EnterCriticalSection(&self->lock);
	self->again = TRUE;
	if (!self->busy && !self->ended) {
		self->busy = TRUE;
		self->runner = GetCurrentThreadId();
		ResetEvent(self->idle);
		while (self->again) {
			self->again = FALSE;
			while (advance(self))
				;
		}
		self->busy = FALSE;
		SetEvent(self->idle);
	}
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static IMFAsyncCallbackVtbl face_table = {face_query, face_reference, face_release, face_parameters, face_invoke};

/* ---- what is shown ---- */

static HRESULT add(paced *self, item *added)
{
	LONGLONG duration = 0;
	EnterCriticalSection(&self->lock);
	if (self->ended) {
		LeaveCriticalSection(&self->lock);
		free_item(added);
		return MF_E_STREAMSINK_REMOVED;
	}
	if (added->marker) {
		added->time = self->end;
		added->timed = self->end_known;
	} else {
		IMFSample_GetSampleDuration(added->sample, &duration);
		self->end = added->time + duration;
		self->end_known = added->timed;
		++self->samples;
		if (self->asked)
			--self->asked;
		self->complete = FALSE;
	}
	if (self->last)
		self->last->next = added;
	else
		self->first = added;
	self->last = added;
	ask(self);
	LeaveCriticalSection(&self->lock);
	wake(self);
	return S_OK;
}

HRESULT add_paced(paced *self, IMFSample *sample)
{
	item *const added = LocalAlloc(LPTR, sizeof *added);
	if (!added)
		return E_OUTOFMEMORY;
	added->sample = sample;
	IMFSample_AddRef(sample);
	added->timed = SUCCEEDED(IMFSample_GetSampleTime(sample, &added->time));
	return add(self, added);
}

HRESULT mark_paced(paced *self, BOOL ends, const PROPVARIANT *context)
{
	item *const added = LocalAlloc(LPTR, sizeof *added);
	HRESULT status;
	if (!added)
		return E_OUTOFMEMORY;
	added->marker = TRUE;
	if (context && FAILED(status = PropVariantCopy(&added->context, context))) {
		free_item(added);
		return status;
	}
	EnterCriticalSection(&self->lock);
	self->complete |= ends;
	LeaveCriticalSection(&self->lock);
	return add(self, added);
}

HRESULT flush_paced(paced *self)
{
	EnterCriticalSection(&self->lock);
	drop_all(self);
	ask(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

HRESULT preroll_paced(paced *self)
{
	EnterCriticalSection(&self->lock);
	/* What was asked for before may never come. */
	self->prerolling = TRUE;
	self->asked = 0;
	ask(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

/* ---- the clock ---- */

void set_paced_clock(paced *self, IMFPresentationClock *clock)
{
	IMFPresentationClock *old;
	EnterCriticalSection(&self->lock);
	old = self->clock;
	if ((self->clock = clock))
		IMFPresentationClock_AddRef(clock);
	LeaveCriticalSection(&self->lock);
	if (old)
		IMFPresentationClock_Release(old);
}

static HRESULT enter_state(paced *self, MFCLOCK_STATE state, MediaEventType said)
{
	self->state = state;
	say(self, said, S_OK, NULL);
	ask(self);
	wake(self);
	return S_OK;
}

HRESULT start_paced(paced *self, LONGLONG offset)
{
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	/* What was asked for before a jump may never come. */
	if (offset != PRESENTATION_CURRENT_POSITION) {
		self->asked = 0;
		if (!self->first)
			self->complete = FALSE;
	}
	if (self->ended)
		status = MF_E_SHUTDOWN;
	else if (offset != PRESENTATION_CURRENT_POSITION || self->state != MFCLOCK_STATE_RUNNING)
		status = enter_state(self, MFCLOCK_STATE_RUNNING, MEStreamSinkStarted);
	LeaveCriticalSection(&self->lock);
	return status;
}

HRESULT stop_paced(paced *self)
{
	EnterCriticalSection(&self->lock);
	if (self->state != MFCLOCK_STATE_STOPPED) {
		drop_all(self);
		self->asked = 0;
		self->prerolling = FALSE;
		enter_state(self, MFCLOCK_STATE_STOPPED, MEStreamSinkStopped);
	}
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT turn(paced *self, MFCLOCK_STATE from, MFCLOCK_STATE to, MediaEventType said)
{
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = self->state == from ? enter_state(self, to, said) : MF_E_INVALID_STATE_TRANSITION;
	LeaveCriticalSection(&self->lock);
	return status;
}

HRESULT pause_paced(paced *self) { return turn(self, MFCLOCK_STATE_RUNNING, MFCLOCK_STATE_PAUSED, MEStreamSinkPaused); }
HRESULT restart_paced(paced *self) { return turn(self, MFCLOCK_STATE_PAUSED, MFCLOCK_STATE_RUNNING, MEStreamSinkStarted); }

/* ---- making one ---- */

HRESULT make_paced(const pace *pace, IMFMediaEventQueue *events, paced **out)
{
	paced *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &face_table;
	self->references = 1;
	self->pace = *pace;
	if ((self->events = events))
		IMFMediaEventQueue_AddRef(events);
	self->state = MFCLOCK_STATE_STOPPED;
	InitializeCriticalSection(&self->lock);
	if (!(self->idle = CreateEventW(NULL, TRUE, TRUE, NULL))) {
		face_release(&self->face);
		return HRESULT_FROM_WIN32(GetLastError());
	}
	*out = self;
	return S_OK;
}

void end_paced(paced *self)
{
	BOOL shows;
	EnterCriticalSection(&self->lock);
	self->ended = TRUE;
	drop_all(self);
	shows = self->busy && self->runner == GetCurrentThreadId();
	LeaveCriticalSection(&self->lock);
	/* What is shown may itself end the sink. */
	if (!shows)
		WaitForSingleObject(self->idle, INFINITE);
	set_paced_clock(self, NULL);
}

void free_paced(paced *self) { face_release(&self->face); }
