/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The film: the streams a program adds, and the graph that a file is rendered with. */
#include "amstream.h"

typedef struct {
	IAMMultiMediaStream face;
	LONG references;
	STREAM_TYPE type;
	BOOL started;
	IGraphBuilder *graph;
	hub *hub;
	STREAM_STATE state;
} film;

static film *of_face(IAMMultiMediaStream *self) { return CONTAINING_RECORD(self, film, face); }

static HRESULT WINAPI face_query(IAMMultiMediaStream *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMultiMediaStream) || same(iid, &IID_IAMMultiMediaStream) ? self : NULL;
	return *out ? InterlockedIncrement(&of_face(self)->references), S_OK : E_NOINTERFACE;
}
static ULONG WINAPI face_reference(IAMMultiMediaStream *self) { return InterlockedIncrement(&of_face(self)->references); }

static HRESULT control(film *self, BOOL run)
{
	IMediaControl *control;
	HRESULT status;
	if (!self->graph)
		return S_OK;
	if (FAILED(status = IGraphBuilder_QueryInterface(self->graph, &IID_IMediaControl, (void **)&control)))
		return status;
	if ((status = run ? IMediaControl_Run(control) : IMediaControl_Stop(control)) == S_FALSE) {
		OAFilterState state;
		status = IMediaControl_GetState(control, INFINITE, &state);
	}
	IMediaControl_Release(control);
	return status;
}

static ULONG WINAPI face_release(IAMMultiMediaStream *self)
{
	film *const mine = of_face(self);
	const ULONG left = InterlockedDecrement(&mine->references);
	ULONG index;
	if (left)
		return left;
	control(mine, FALSE);
	for (index = 0; index < mine->hub->count; ++index)
		mine->hub->channels[index]->film = NULL;
	if (mine->graph) {
		IGraphBuilder_RemoveFilter(mine->graph, &mine->hub->filter.face);
		IGraphBuilder_Release(mine->graph);
	}
	release_filter(&mine->hub->filter);
	LocalFree(mine);
	return 0;
}

static HRESULT seeking_of(film *self, IMediaSeeking **out)
{
	return self->graph && self->hub->seeking ? IGraphBuilder_QueryInterface(self->graph, &IID_IMediaSeeking, (void **)out) : E_NOINTERFACE;
}
