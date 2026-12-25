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
