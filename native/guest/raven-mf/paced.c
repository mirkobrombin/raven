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
