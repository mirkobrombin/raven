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

static HRESULT query_stream(single_sink *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	return give(self, same(iid, &IID_IUnknown) || same(iid, &IID_IMFMediaEventGenerator) || same(iid, &IID_IMFStreamSink) ? (void *)&self->stream :
		same(iid, &IID_IMFMediaTypeHandler) ? (void *)&self->handler :
		same(iid, &IID_IMFGetService) ? (void *)&self->services : NULL, out);
}

/* ---- the sink ---- */

FACE(IMFMediaSink, sink, query_sink)

static HRESULT WINAPI sink_characteristics(IMFMediaSink *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = of_sink(self)->traits;
	return of_sink(self)->shut ? MF_E_SHUTDOWN : S_OK;
}

static HRESULT WINAPI sink_add_stream(IMFMediaSink *self, DWORD id, IMFMediaType *type, IMFStreamSink **out)
{
	return of_sink(self)->shut ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED;
}

static HRESULT WINAPI sink_remove_stream(IMFMediaSink *self, DWORD id) { return of_sink(self)->shut ? MF_E_SHUTDOWN : MF_E_STREAMSINKS_FIXED; }

static HRESULT WINAPI sink_count(IMFMediaSink *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = 1;
	return of_sink(self)->shut ? MF_E_SHUTDOWN : S_OK;
}

static HRESULT give_stream(single_sink *self, DWORD number, HRESULT unknown, IMFStreamSink **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->shut)
		return MF_E_SHUTDOWN;
	return number ? unknown : give(self, &self->stream, (void **)out);
}

static HRESULT WINAPI sink_by_index(IMFMediaSink *self, DWORD index, IMFStreamSink **out) { return give_stream(of_sink(self), index, MF_E_INVALIDINDEX, out); }
static HRESULT WINAPI sink_by_id(IMFMediaSink *self, DWORD id, IMFStreamSink **out) { return give_stream(of_sink(self), id, MF_E_INVALIDSTREAMNUMBER, out); }

static HRESULT WINAPI sink_set_clock(IMFMediaSink *face, IMFPresentationClock *clock)
{
	single_sink *const self = of_sink(face);
	IMFPresentationClock *old;
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (self->shut) {
		LeaveCriticalSection(&self->lock);
		return MF_E_SHUTDOWN;
	}
	old = self->clock;
	if ((self->clock = clock))
		IMFPresentationClock_AddRef(clock);
	LeaveCriticalSection(&self->lock);
	self->operations->set_clock(self->owner, clock);
	if (old) {
		IMFPresentationClock_RemoveClockStateSink(old, &self->state);
		IMFPresentationClock_Release(old);
	}
	if (clock)
		status = IMFPresentationClock_AddClockStateSink(clock, &self->state);
	return status;
}

static HRESULT WINAPI sink_get_clock(IMFMediaSink *face, IMFPresentationClock **out)
{
	single_sink *const self = of_sink(face);
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if ((*out = self->clock))
		IMFPresentationClock_AddRef(*out);
	else
		status = self->shut ? MF_E_SHUTDOWN : MF_E_NO_CLOCK;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI sink_shutdown(IMFMediaSink *self) { return shut_down(of_sink(self)); }

static IMFMediaSinkVtbl sink_table = {
	sink_query, sink_reference, sink_release, sink_characteristics, sink_add_stream, sink_remove_stream, sink_count, sink_by_index, sink_by_id, sink_set_clock,
	sink_get_clock, sink_shutdown
};
