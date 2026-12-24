/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the interfaces of a media sink with one stream. */
#include "sink.h"

struct single_sink {
	IMFMediaSink sink;
	IMFMediaSinkPreroll preroll;
	IMFClockStateSink state;
	IMFGetService services;
	IMFMediaEventGenerator generator;
	IMFStreamSink stream;
	IMFMediaTypeHandler handler;
	LONG references;
	CRITICAL_SECTION lock;
	IMFMediaEventQueue *events, *stream_events;
	IMFPresentationClock *clock;
	IMFMediaType *type;
	const sink_operations *operations;
	void *owner;
	DWORD traits;
	BOOL shut;
};

#define FACE(iface, member, query) FACE_OF(single_sink, iface, member, query)

static ULONG reference(single_sink *self) { return (ULONG)InterlockedIncrement(&self->references); }

static HRESULT shut_down(single_sink *self)
{
	IMFPresentationClock *clock;
	BOOL was_shut;
	EnterCriticalSection(&self->lock);
	was_shut = self->shut;
	self->shut = TRUE;
	clock = self->clock;
	self->clock = NULL;
	LeaveCriticalSection(&self->lock);
	if (was_shut)
		return MF_E_SHUTDOWN;
	if (clock) {
		IMFPresentationClock_RemoveClockStateSink(clock, &self->state);
		IMFPresentationClock_Release(clock);
	}
	if (self->owner)
		self->operations->end(self->owner);
	if (self->events)
		IMFMediaEventQueue_Shutdown(self->events);
	if (self->stream_events)
		IMFMediaEventQueue_Shutdown(self->stream_events);
	return S_OK;
}

static ULONG release(single_sink *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	shut_down(self);
	if (self->owner)
		self->operations->free(self->owner);
	if (self->type)
		IMFMediaType_Release(self->type);
	if (self->events)
		IMFMediaEventQueue_Release(self->events);
	if (self->stream_events)
		IMFMediaEventQueue_Release(self->stream_events);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

static HRESULT give(single_sink *self, void *found, void **out)
{
	if (!(*out = found))
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

static HRESULT query_sink(single_sink *self, REFIID iid, void **out)
{
	void *found;
	if (!out)
		return E_POINTER;
	found = same(iid, &IID_IUnknown) || same(iid, &IID_IMFMediaSink) ? (void *)&self->sink :
		same(iid, &IID_IMFMediaSinkPreroll) && self->traits & MEDIASINK_CAN_PREROLL ? (void *)&self->preroll :
		same(iid, &IID_IMFClockStateSink) ? (void *)&self->state :
		same(iid, &IID_IMFGetService) ? (void *)&self->services :
		same(iid, &IID_IMFMediaEventGenerator) ? (void *)&self->generator : NULL;
	return found || !self->operations->query ? give(self, found, out) : self->operations->query(self->owner, iid, out);
}
