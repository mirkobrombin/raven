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

static HRESULT WINAPI face_about(IAMMultiMediaStream *self, DWORD *flags, STREAM_TYPE *type)
{
	film *const mine = of_face(self);
	if (flags)
		*flags = (mine->hub->filter.clock ? MMSSF_HASCLOCK : 0) | (mine->hub->seeking ? MMSSF_SUPPORTSEEK : 0);
	if (type)
		*type = mine->type;
	return S_OK;
}
static HRESULT WINAPI face_stream(IAMMultiMediaStream *self, REFMSPID purpose, IMediaStream **out)
{
	return IMediaStreamFilter_GetMediaStream(&of_face(self)->hub->face, purpose, out);
}
static HRESULT WINAPI face_streams(IAMMultiMediaStream *self, LONG index, IMediaStream **out)
{
	return IMediaStreamFilter_EnumMediaStreams(&of_face(self)->hub->face, index, out);
}
static HRESULT WINAPI face_state(IAMMultiMediaStream *self, STREAM_STATE *out) { return out ? (*out = of_face(self)->state, S_OK) : E_POINTER; }
static HRESULT WINAPI face_set_state(IAMMultiMediaStream *self, STREAM_STATE state)
{
	HRESULT status;
	if (state != STREAMSTATE_RUN && state != STREAMSTATE_STOP)
		return E_INVALIDARG;
	if (SUCCEEDED(status = control(of_face(self), state == STREAMSTATE_RUN)))
		of_face(self)->state = state;
	return status;
}
static HRESULT WINAPI face_time(IAMMultiMediaStream *self, STREAM_TIME *out) { return out ? hub_time(of_face(self)->hub, out) : E_POINTER; }
static HRESULT WINAPI face_duration(IAMMultiMediaStream *self, STREAM_TIME *out)
{
	IMediaSeeking *seeking;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (FAILED(status = seeking_of(of_face(self), &seeking)))
		return status;
	status = IMediaSeeking_GetDuration(seeking, out);
	IMediaSeeking_Release(seeking);
	return FAILED(status) ? S_FALSE : status;
}
static HRESULT WINAPI face_seek(IAMMultiMediaStream *self, STREAM_TIME time)
{
	IMediaSeeking *seeking;
	HRESULT status;
	if (FAILED(seeking_of(of_face(self), &seeking)))
		return MS_E_NOSEEKING;
	status = IMediaSeeking_SetPositions(seeking, &time, AM_SEEKING_AbsolutePositioning, NULL, AM_SEEKING_NoPositioning);
	IMediaSeeking_Release(seeking);
	return status;
}
static HRESULT WINAPI face_end_event(IAMMultiMediaStream *self, HANDLE *out) { return out ? (*out = of_face(self)->hub->ended, S_OK) : E_POINTER; }

static HRESULT start(film *self, STREAM_TYPE type, IGraphBuilder *graph)
{
	HRESULT status = S_OK;
	if (self->graph && graph && self->graph != graph)
		return E_INVALIDARG;
	if (!self->graph) {
		if (graph)
			IGraphBuilder_AddRef(graph);
		else if (FAILED(status = CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IGraphBuilder, (void **)&graph)))
			return status;
		if (FAILED(status = IGraphBuilder_AddFilter(graph, &self->hub->filter.face, L"MediaStreamFilter"))) {
			IGraphBuilder_Release(graph);
			return status;
		}
		self->graph = graph;
	}
	self->type = type;
	self->started = TRUE;
	return S_OK;
}

static HRESULT WINAPI face_initialize(IAMMultiMediaStream *self, STREAM_TYPE type, DWORD flags, IGraphBuilder *graph)
{
	film *const mine = of_face(self);
	if (type != STREAMTYPE_READ && type != STREAMTYPE_WRITE && type != STREAMTYPE_TRANSFORM)
		return E_INVALIDARG;
	if (flags & ~(DWORD)AMMSF_NOGRAPHTHREAD || (mine->started && mine->type != type))
		return E_INVALIDARG;
	return start(mine, type, graph);
}
static HRESULT WINAPI face_graph(IAMMultiMediaStream *self, IGraphBuilder **out)
{
	if (!out)
		return E_POINTER;
	if ((*out = of_face(self)->graph))
		IGraphBuilder_AddRef(*out);
	return S_OK;
}
static HRESULT WINAPI face_filter(IAMMultiMediaStream *self, IMediaStreamFilter **out)
{
	if (!out)
		return E_POINTER;
	*out = &of_face(self)->hub->face;
	IMediaStreamFilter_AddRef(*out);
	return S_OK;
}

/* The film's own sound plays through the system, without a stream for the program. */
static HRESULT add_renderer(film *self)
{
	IBaseFilter *renderer;
	HRESULT status = CoCreateInstance(&CLSID_DSoundRender, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&renderer);
	if (FAILED(status))
		return status;
	status = IGraphBuilder_AddFilter(self->graph, renderer, L"Sound Renderer");
	IBaseFilter_Release(renderer);
	return status;
}

static HRESULT WINAPI face_add(IAMMultiMediaStream *self, IUnknown *source, const MSPID *purpose, DWORD flags, IMediaStream **out)
{
	film *const mine = of_face(self);
	channel *added = NULL;
	HRESULT status;
	if (out)
		*out = NULL;
	if (!purpose)
		return E_POINTER;
	if (!mine->graph && FAILED(status = start(mine, mine->type, NULL)))
		return status;
	if (flags & AMMSF_ADDDEFAULTRENDERER)
		return !same(purpose, &MSPID_PrimaryAudio) ? MS_E_PURPOSEID : out || source ? E_INVALIDARG : add_renderer(mine);
	if ((added = own_channel(source)) && !added->hub) {
		added->purpose = *purpose;
		added->type = mine->type;
		reference_channel(added);
		status = S_OK;
	} else if (same(purpose, &MSPID_PrimaryVideo))
		status = make_picture_channel(source, purpose, mine->type, &added);
	else if (same(purpose, &MSPID_PrimaryAudio))
		status = source ? E_INVALIDARG : make_sound_channel(purpose, mine->type, &added);
	else
		status = MS_E_PURPOSEID;
	if (FAILED(status))
		return status;
	added->flags = flags;
	if (SUCCEEDED(status = add_channel(mine->hub, added))) {
		added->film = self;
		if (out)
			status = query_channel(added, &IID_IMediaStream, (void **)out);
	}
	release_channel(added);
	return status;
}

/* Renders what comes out of the source, and starts it if the flags say so. */
static HRESULT show(film *self, IBaseFilter *source, DWORD flags)
{
	const DWORD how = (flags & AMMSF_RENDERTYPEMASK) == AMMSF_RENDERALLSTREAMS ? 0 : AM_RENDEREX_RENDERTOEXISTINGRENDERERS;
	IFilterGraph2 *graph;
	IEnumPins *pins;
	IPin *pin;
	HRESULT status = IGraphBuilder_QueryInterface(self->graph, &IID_IFilterGraph2, (void **)&graph);
	if (FAILED(status))
		return status;
	if (!(flags & AMMSF_NORENDER) && SUCCEEDED(status = IBaseFilter_EnumPins(source, &pins))) {
		status = VFW_E_CANNOT_RENDER;
		while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
			PIN_DIRECTION direction;
			if (SUCCEEDED(IPin_QueryDirection(pin, &direction)) && direction == PINDIR_OUTPUT) {
				const HRESULT one = IFilterGraph2_RenderEx(graph, pin, how, NULL);
				status = FAILED(status) ? one : status;
			}
			IPin_Release(pin);
		}
		IEnumPins_Release(pins);
	}
	IFilterGraph2_Release(graph);
	if (FAILED(status))
		return status;
	IMediaStreamFilter_SupportSeeking(&self->hub->face, TRUE);
	if (flags & AMMSF_NOCLOCK) {
		IMediaFilter *whole;
		if (SUCCEEDED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaFilter, (void **)&whole))) {
			IMediaFilter_SetSyncSource(whole, NULL);
			IMediaFilter_Release(whole);
		}
	}
	return flags & AMMSF_RUN ? face_set_state(&self->face, STREAMSTATE_RUN) : S_OK;
}

static HRESULT WINAPI face_open(IAMMultiMediaStream *self, LPCWSTR path, DWORD flags)
{
	film *const mine = of_face(self);
	IBaseFilter *source;
	HRESULT status;
	if (!path)
		return E_POINTER;
	if (!mine->graph && FAILED(status = start(mine, mine->type, NULL)))
		return status;
	if (FAILED(status = IGraphBuilder_AddSourceFilter(mine->graph, path, L"Source", &source)))
		return status;
	if (FAILED(status = show(mine, source, flags)))
		IGraphBuilder_RemoveFilter(mine->graph, source);
	IBaseFilter_Release(source);
	return status;
}
static HRESULT WINAPI face_open_moniker(IAMMultiMediaStream *self, IBindCtx *context, IMoniker *moniker, DWORD flags)
{
	film *const mine = of_face(self);
	IFilterGraph2 *graph;
	IBaseFilter *source;
	HRESULT status;
	if (!moniker)
		return E_POINTER;
	if (!mine->graph && FAILED(status = start(mine, mine->type, NULL)))
		return status;
	if (FAILED(status = IGraphBuilder_QueryInterface(mine->graph, &IID_IFilterGraph2, (void **)&graph)))
		return status;
	status = IFilterGraph2_AddSourceFilterForMoniker(graph, moniker, context, L"Source", &source);
	IFilterGraph2_Release(graph);
	if (FAILED(status))
		return status;
	if (FAILED(status = show(mine, source, flags)))
		IGraphBuilder_RemoveFilter(mine->graph, source);
	IBaseFilter_Release(source);
	return status;
}
static HRESULT WINAPI face_render(IAMMultiMediaStream *self, DWORD flags) { return (void)self, flags & ~(DWORD)AMMSF_NOCLOCK ? E_INVALIDARG : S_OK; }
static IAMMultiMediaStreamVtbl face_table = {face_query, face_reference, face_release, face_about, face_stream, face_streams, face_state, face_set_state,
	face_time, face_duration, face_seek, face_end_event, face_initialize, face_graph, face_filter, face_add, face_open, face_open_moniker, face_render};

HRESULT make_film(REFIID iid, void **out)
{
	film *const made = LocalAlloc(LPTR, sizeof *made);
	IMediaStreamFilter *filter;
	HRESULT status;
	if (!made)
		return E_OUTOFMEMORY;
	if (FAILED(status = make_hub(NULL, &IID_IMediaStreamFilter, (void **)&filter))) {
		LocalFree(made);
		return status;
	}
	made->face.lpVtbl = &face_table;
	made->references = 1;
	made->hub = hub_of_face(filter);
	status = face_query(&made->face, iid, out);
	face_release(&made->face);
	return status;
}
