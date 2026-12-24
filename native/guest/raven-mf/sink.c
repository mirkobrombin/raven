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

FACE(IMFMediaSinkPreroll, preroll, query_sink)
static HRESULT WINAPI preroll_notify(IMFMediaSinkPreroll *self, MFTIME start) { return of_preroll(self)->operations->preroll(of_preroll(self)->owner); }
static IMFMediaSinkPrerollVtbl preroll_table = {preroll_query, preroll_reference, preroll_release, preroll_notify};

/* ---- following the clock ---- */

FACE(IMFClockStateSink, state, query_sink)

/* Passes a change of the clock on. */
#define CHANGE(name, parameters, ...) \
static HRESULT WINAPI state_##name parameters { return of_state(self)->operations->name(of_state(self)->owner, __VA_ARGS__); }
CHANGE(start, (IMFClockStateSink *self, MFTIME moment, LONGLONG offset), moment, offset)
CHANGE(stop, (IMFClockStateSink *self, MFTIME moment), moment)
CHANGE(pause, (IMFClockStateSink *self, MFTIME moment), moment)
CHANGE(restart, (IMFClockStateSink *self, MFTIME moment), moment)
CHANGE(rate, (IMFClockStateSink *self, MFTIME moment, float rate), moment, rate)
static IMFClockStateSinkVtbl state_table = {state_query, state_reference, state_release, state_start, state_stop, state_pause, state_restart, state_rate};

/* ---- the events of the sink ---- */

FACE(IMFMediaEventGenerator, generator, query_sink)
EVENTS(IMFMediaEventGenerator, generator, events)
static IMFMediaEventGeneratorVtbl generator_table = {
	generator_query, generator_reference, generator_release, generator_get_event, generator_begin_event, generator_end_event, generator_queue_event
};

/* ---- the stream ---- */

FACE(IMFStreamSink, stream, query_stream)
EVENTS(IMFStreamSink, stream, stream_events)

static HRESULT WINAPI stream_sink(IMFStreamSink *face, IMFMediaSink **out)
{
	single_sink *const self = of_stream(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return self->shut ? MF_E_STREAMSINK_REMOVED : give(self, &self->sink, (void **)out);
}

static HRESULT WINAPI stream_identifier(IMFStreamSink *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	return of_stream(self)->shut ? MF_E_STREAMSINK_REMOVED : S_OK;
}

static HRESULT WINAPI stream_handler(IMFStreamSink *face, IMFMediaTypeHandler **out)
{
	single_sink *const self = of_stream(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return self->shut ? MF_E_STREAMSINK_REMOVED : give(self, &self->handler, (void **)out);
}

static HRESULT WINAPI stream_sample(IMFStreamSink *face, IMFSample *sample)
{
	single_sink *const self = of_stream(face);
	if (!sample)
		return E_POINTER;
	return self->shut ? MF_E_STREAMSINK_REMOVED : self->operations->add(self->owner, sample);
}

static HRESULT WINAPI stream_marker(IMFStreamSink *face, MFSTREAMSINK_MARKER_TYPE kind, const PROPVARIANT *value, const PROPVARIANT *context)
{
	single_sink *const self = of_stream(face);
	return self->shut ? MF_E_STREAMSINK_REMOVED : self->operations->mark(self->owner, kind == MFSTREAMSINK_MARKER_ENDOFSEGMENT, context);
}

static HRESULT WINAPI stream_flush(IMFStreamSink *face)
{
	single_sink *const self = of_stream(face);
	return self->shut ? MF_E_STREAMSINK_REMOVED : self->operations->flush(self->owner);
}

static IMFStreamSinkVtbl stream_table = {
	stream_query, stream_reference, stream_release, stream_get_event, stream_begin_event, stream_end_event, stream_queue_event, stream_sink, stream_identifier,
	stream_handler, stream_sample, stream_marker, stream_flush
};

/* ---- the types it plays ---- */

FACE(IMFMediaTypeHandler, handler, query_stream)

static HRESULT WINAPI handler_supports(IMFMediaTypeHandler *self, IMFMediaType *type, IMFMediaType **closest)
{
	if (closest)
		*closest = NULL;
	return type ? of_handler(self)->operations->supports(of_handler(self)->owner, type) : E_POINTER;
}

static HRESULT WINAPI handler_count(IMFMediaTypeHandler *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = of_handler(self)->operations->type_count;
	return S_OK;
}

static HRESULT WINAPI handler_by_index(IMFMediaTypeHandler *self, DWORD index, IMFMediaType **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (index >= of_handler(self)->operations->type_count)
		return MF_E_NO_MORE_TYPES;
	return of_handler(self)->operations->type(of_handler(self)->owner, index, out);
}

static HRESULT WINAPI handler_set(IMFMediaTypeHandler *face, IMFMediaType *type)
{
	single_sink *const self = of_handler(face);
	HRESULT status;
	if (!type)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = self->operations->set_type(self->owner, type))) {
		IMFMediaType_AddRef(type);
		if (self->type)
			IMFMediaType_Release(self->type);
		self->type = type;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI handler_get(IMFMediaTypeHandler *face, IMFMediaType **out)
{
	single_sink *const self = of_handler(face);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if ((*out = self->type))
		IMFMediaType_AddRef(*out);
	LeaveCriticalSection(&self->lock);
	return *out ? S_OK : MF_E_NOT_INITIALIZED;
}

static HRESULT WINAPI handler_major(IMFMediaTypeHandler *self, GUID *out)
{
	if (!out)
		return E_POINTER;
	return of_handler(self)->operations->major(of_handler(self)->owner, out);
}

static IMFMediaTypeHandlerVtbl handler_table = {
	handler_query, handler_reference, handler_release, handler_supports, handler_count, handler_by_index, handler_set, handler_get, handler_major
};

/* ---- its services ---- */

FACE(IMFGetService, services, query_sink)

static HRESULT WINAPI services_get(IMFGetService *face, REFGUID service, REFIID iid, void **out)
{
	single_sink *const self = of_services(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->shut)
		return MF_E_SHUTDOWN;
	return self->operations->service ? self->operations->service(self->owner, service, iid, out) : MF_E_UNSUPPORTED_SERVICE;
}

static IMFGetServiceVtbl services_table = {services_query, services_reference, services_release, services_get};

/* ---- making one ---- */

HRESULT make_sink(const sink_operations *operations, DWORD traits, single_sink **out)
{
	single_sink *const self = LocalAlloc(LPTR, sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	self->sink.lpVtbl = &sink_table;
	self->preroll.lpVtbl = &preroll_table;
	self->state.lpVtbl = &state_table;
	self->services.lpVtbl = &services_table;
	self->generator.lpVtbl = &generator_table;
	self->stream.lpVtbl = &stream_table;
	self->handler.lpVtbl = &handler_table;
	self->operations = operations;
	self->traits = traits;
	self->references = 1;
	InitializeCriticalSection(&self->lock);
	if (FAILED(status = MFCreateEventQueue(&self->events)) || FAILED(status = MFCreateEventQueue(&self->stream_events))) {
		release(self);
		return status;
	}
	*out = self;
	return S_OK;
}

void own_sink(single_sink *self, void *owner) { self->owner = owner; }
IMFMediaSink *face_of_sink(single_sink *self) { return &self->sink; }
IMFMediaEventQueue *events_of_sink(single_sink *self) { return self->stream_events; }
ULONG reference_sink(single_sink *self) { return reference(self); }
ULONG release_sink(single_sink *self) { return release(self); }
