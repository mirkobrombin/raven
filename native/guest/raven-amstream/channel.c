/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The streams of a film and their samples, whatever they hold. */
#include "amstream.h"

static channel *of_face(IAMMediaStream *self) { return CONTAINING_RECORD(self, channel, face); }

ULONG reference_channel(channel *self) { return InterlockedIncrement(&self->references); }

ULONG release_channel(channel *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		self->class->destroy(self);
		LocalFree(self);
	}
	return left;
}

HRESULT query_channel(channel *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	/* A plain stream is the interface of its kind, as programs that ask for the one expect the other. */
	if (!same(iid, &IID_IAMMediaStream))
		return self->class->query(self, iid, out);
	*out = &self->face;
	reference_channel(self);
	return S_OK;
}

HRESULT channel_film(channel *self, IMultiMediaStream **out)
{
	if (!out)
		return E_POINTER;
	if (!(*out = (IMultiMediaStream *)self->film))
		return S_FALSE;
	IMultiMediaStream_AddRef(*out);
	return S_OK;
}

HRESULT channel_about(channel *self, MSPID *purpose, STREAM_TYPE *type)
{
	if (purpose)
		*purpose = self->purpose;
	if (type)
		*type = self->type;
	return S_OK;
}

static HRESULT WINAPI face_query(IAMMediaStream *self, REFIID iid, void **out) { return query_channel(of_face(self), iid, out); }
static ULONG WINAPI face_reference(IAMMediaStream *self) { return reference_channel(of_face(self)); }
static ULONG WINAPI face_release(IAMMediaStream *self) { return release_channel(of_face(self)); }
static HRESULT WINAPI face_film(IAMMediaStream *self, IMultiMediaStream **out) { return channel_film(of_face(self), out); }
static HRESULT WINAPI face_about(IAMMediaStream *self, MSPID *purpose, STREAM_TYPE *type) { return channel_about(of_face(self), purpose, type); }
static HRESULT WINAPI face_same(IAMMediaStream *self, IMediaStream *other, DWORD flags) { return (void)self, (void)other, (void)flags, E_NOTIMPL; }
static HRESULT WINAPI face_allocate(IAMMediaStream *self, DWORD flags, IStreamSample **out)
{
	return !out ? E_POINTER : of_face(self)->class->make_sample(of_face(self), flags, out);
}
static HRESULT WINAPI face_share(IAMMediaStream *self, IStreamSample *sample, DWORD flags, IStreamSample **out)
{
	return (void)self, (void)sample, (void)flags, (void)out, E_NOTIMPL;
}
static HRESULT WINAPI face_end(IAMMediaStream *self, DWORD flags) { return (void)flags, channel_end(of_face(self)); }
static HRESULT WINAPI face_initialize(IAMMediaStream *self, IUnknown *source, DWORD flags, REFMSPID purpose, const STREAM_TYPE type)
{
	(void)source, (void)flags;
	if (!purpose)
		return E_POINTER;
	of_face(self)->purpose = *purpose;
	of_face(self)->type = type;
	return S_OK;
}
static HRESULT WINAPI face_state(IAMMediaStream *self, FILTER_STATE state) { return (void)self, (void)state, S_OK; }
static HRESULT WINAPI face_join_film(IAMMediaStream *self, IAMMultiMediaStream *film)
{
	of_face(self)->film = film;
	return S_OK;
}
static HRESULT WINAPI face_join_filter(IAMMediaStream *self, IMediaStreamFilter *filter) { return (void)self, (void)filter, S_OK; }
static HRESULT WINAPI face_join_graph(IAMMediaStream *self, IFilterGraph *graph) { return (void)self, (void)graph, S_OK; }
static IAMMediaStreamVtbl face_table = {face_query, face_reference, face_release, face_film, face_about, face_same, face_allocate, face_share, face_end,
	face_initialize, face_state, face_join_film, face_join_filter, face_join_graph};

channel *own_channel(IUnknown *stream)
{
	IAMMediaStream *face;
	channel *found = NULL;
	if (!stream || FAILED(IUnknown_QueryInterface(stream, &IID_IAMMediaStream, (void **)&face)))
		return NULL;
	if (face->lpVtbl == &face_table)
		found = of_face(face);
	IAMMediaStream_Release(face);
	return found;
}

void begin_channel(channel *self, const channel_class *class, REFGUID purpose, STREAM_TYPE type)
{
	self->face.lpVtbl = &face_table;
	self->references = 1;
	self->class = class;
	self->purpose = *purpose;
	self->type = type;
}

HRESULT channel_end(channel *self)
{
	hub *const owner = self->hub;
	sample *item;
	if (!owner)
		return S_OK;
	EnterCriticalSection(&owner->waiting);
	self->ended = TRUE;
	while ((item = self->first)) {
		/* Sound that does not fill a whole buffer still counts. */
		const HRESULT status = self->class->finish(item);
		item->again = FALSE;
		complete_sample(item, status == S_FALSE ? MS_S_ENDOFSTREAM : status);
	}
	LeaveCriticalSection(&owner->waiting);
	return S_OK;
}

/* ---- samples ---- */

void begin_sample(sample *self, void *table, channel *owner, void (*destroy)(sample *self))
{
	self->table = table;
	self->references = 1;
	self->channel = owner;
	self->done = CreateEventW(NULL, TRUE, TRUE, NULL);
	self->destroy = destroy;
	reference_channel(owner);
}

ULONG reference_sample(sample *self) { return InterlockedIncrement(&self->references); }

ULONG release_sample(sample *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	self->destroy(self);
	CloseHandle(self->done);
	release_channel(self->channel);
	LocalFree(self);
	return 0;
}

HRESULT sample_times(sample *self, STREAM_TIME *start, STREAM_TIME *end, STREAM_TIME *now)
{
	if (start)
		*start = self->start;
	if (end)
		*end = self->end;
	if (now) {
		*now = 0;
		if (self->channel->hub)
			hub_time(self->channel->hub, now);
	}
	return S_OK;
}

static void take_from_list(sample *self)
{
	sample **at = &self->channel->first;
	while (*at && *at != self)
		at = &(*at)->next;
	if (*at)
		*at = self->next;
	self->next = NULL;
}

static void put_in_list(sample *self)
{
	sample **at = &self->channel->first;
	while (*at)
		at = &(*at)->next;
	*at = self;
	self->status = MS_S_PENDING;
	self->filled = 0;
	ResetEvent(self->done);
	reference_sample(self);
}

void complete_sample(sample *self, HRESULT status)
{
	take_from_list(self);
	self->status = status;
	if (self->event)
		SetEvent(self->event);
	if (self->call)
		QueueUserAPC(self->call, self->thread, self->context);
	if (self->again && status == S_OK)
		put_in_list(self);
	else {
		if (self->thread)
			CloseHandle(self->thread);
		self->thread = NULL;
		SetEvent(self->done);
	}
	release_sample(self);
}

HRESULT update_sample(sample *self, DWORD flags, HANDLE event, PAPCFUNC call, DWORD_PTR context)
{
	channel *const owner = self->channel;
	hub *const at = owner->hub;
	HRESULT status = MS_S_PENDING;
	if (event && call)
		return E_INVALIDARG;
	if (!at)
		return MS_E_NOTRUNNING;
	EnterCriticalSection(&at->waiting);
	if (self->status == MS_S_PENDING)
		status = MS_E_BUSY;
	else if (at->filter.state != State_Running)
		status = MS_E_NOTRUNNING;
	else if (owner->ended || !owner->pin->peer)
		status = MS_S_ENDOFSTREAM;
	else {
		self->event = event;
		self->call = call;
		self->context = context;
		self->again = (flags & SSUPDATE_CONTINUOUS) != 0;
		self->thread = NULL;
		if (call)
			DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self->thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
		put_in_list(self);
		WakeAllConditionVariable(&at->changed);
	}
	LeaveCriticalSection(&at->waiting);
	if (status != MS_S_PENDING || event || call || flags & (SSUPDATE_ASYNC | SSUPDATE_CONTINUOUS))
		return status;
	WaitForSingleObject(self->done, INFINITE);
	return self->status;
}

HRESULT sample_status(sample *self, DWORD flags, DWORD timeout)
{
	hub *const at = self->channel->hub;
	HRESULT status;
	if (!at)
		return self->status;
	if (flags & COMPSTAT_WAIT) {
		/* A sample that is filled again and again is only over once it is told so. */
		EnterCriticalSection(&at->waiting);
		self->again = FALSE;
		LeaveCriticalSection(&at->waiting);
		WaitForSingleObject(self->done, timeout);
	}
	EnterCriticalSection(&at->waiting);
	if (self->status == MS_S_PENDING && flags & (COMPSTAT_NOUPDATEOK | COMPSTAT_ABORT)) {
		self->again = FALSE;
		complete_sample(self, flags & COMPSTAT_ABORT ? E_ABORT : MS_S_NOUPDATE);
	}
	status = self->status;
	LeaveCriticalSection(&at->waiting);
	return status;
}
