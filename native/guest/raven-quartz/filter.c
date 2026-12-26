/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what every filter does. */
#include "quartz.h"

HRESULT list_pins(filter *owner, IEnumPins **out);

HRESULT query_filter(filter *self, REFIID iid, void **out) { return query_joint(&self->joint, iid, out); }
ULONG reference_filter(filter *self) { return reference_joint(&self->joint); }
ULONG release_filter(filter *self) { return release_joint(&self->joint); }

static void destroy_filter(void *owner)
{
	filter *const self = owner;
	pin *old;
	if (self->class->destroy)
		self->class->destroy(self);
	remove_pins(self, 0);
	for (; (old = self->retired); LocalFree(old))
		self->retired = old->retired;
	LocalFree(self->pins);
	if (self->clock)
		IReferenceClock_Release(self->clock);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

static HRESULT find_in_filter(void *owner, REFIID iid, void **out)
{
	filter *const self = owner;
	if (!same(iid, &IID_IPersist) && !same(iid, &IID_IMediaFilter) && !same(iid, &IID_IBaseFilter))
		return self->class->query ? self->class->query(self, iid, out) : E_NOINTERFACE;
	*out = &self->face;
	reference_filter(self);
	return S_OK;
}

FACE_OF(filter, IBaseFilter, face, query_filter, reference_filter, release_filter)

static HRESULT WINAPI face_class(IBaseFilter *self, CLSID *out) { return out ? (*out = of_face(self)->identity, S_OK) : E_POINTER; }

static HRESULT do_step(filter *self, HRESULT (*step)(filter *), FILTER_STATE after)
{
	const HRESULT status = step ? step(self) : S_OK;
	if (SUCCEEDED(status))
		InterlockedExchange(&self->state, after);
	return status;
}

/* The filter counts as stopped before its threads end, so what they still deliver to it is turned away. */
static HRESULT WINAPI face_stop(IBaseFilter *self)
{
	filter *const mine = of_face(self);
	if (mine->state == State_Stopped)
		return S_OK;
	InterlockedExchange(&mine->state, State_Stopped);
	return mine->class->stop ? mine->class->stop(mine) : S_OK;
}

/* And as paused before its threads start, as the first samples may come at once. */
static HRESULT WINAPI face_pause(IBaseFilter *self)
{
	filter *const mine = of_face(self);
	HRESULT status = S_OK;
	if (mine->state == State_Running)
		status = do_step(mine, mine->class->hold, State_Paused);
	else if (mine->state == State_Stopped) {
		InterlockedExchange(&mine->state, State_Paused);
		if (mine->class->pause && FAILED(status = mine->class->pause(mine)))
			InterlockedExchange(&mine->state, State_Stopped);
	}
	return FAILED(status) || !mine->class->settled ? status : mine->class->settled(mine, 0) == S_OK ? S_OK : S_FALSE;
}

static HRESULT WINAPI face_run(IBaseFilter *self, REFERENCE_TIME start)
{
	filter *const mine = of_face(self);
	HRESULT status = S_OK;
	if (mine->state == State_Running)
		return S_OK;
	if (mine->state == State_Stopped && FAILED(status = IBaseFilter_Pause(self)))
		return status;
	mine->started = start;
	if (mine->class->run && FAILED(status = mine->class->run(mine, start)))
		return status;
	InterlockedExchange(&mine->state, State_Running);
	return S_OK;
}

static HRESULT WINAPI face_state(IBaseFilter *self, DWORD timeout, FILTER_STATE *out)
{
	filter *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	*out = mine->state;
	return *out == State_Stopped || !mine->class->settled ? S_OK : mine->class->settled(mine, timeout);
}

static HRESULT WINAPI face_set_clock(IBaseFilter *self, IReferenceClock *clock)
{
	filter *const mine = of_face(self);
	IReferenceClock *old;
	if (clock)
		IReferenceClock_AddRef(clock);
	EnterCriticalSection(&mine->lock);
	old = mine->clock;
	mine->clock = clock;
	LeaveCriticalSection(&mine->lock);
	if (mine->class->clocked)
		mine->class->clocked(mine, clock);
	if (old)
		IReferenceClock_Release(old);
	return S_OK;
}

static HRESULT WINAPI face_clock(IBaseFilter *self, IReferenceClock **out)
{
	filter *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	if ((*out = mine->clock))
		IReferenceClock_AddRef(*out);
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}

static HRESULT WINAPI face_pins(IBaseFilter *self, IEnumPins **out) { return out ? list_pins(of_face(self), out) : E_POINTER; }

static HRESULT WINAPI face_find(IBaseFilter *self, const WCHAR *id, IPin **out)
{
	filter *const mine = of_face(self);
	ULONG index;
	if (!id || !out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&mine->lock);
	for (index = 0; index < mine->count && !*out; ++index)
		if (!lstrcmpW(mine->pins[index]->id ? mine->pins[index]->id : mine->pins[index]->name, id)) {
			*out = &mine->pins[index]->face;
			IPin_AddRef(*out);
		}
	LeaveCriticalSection(&mine->lock);
	return *out ? S_OK : VFW_E_NOT_FOUND;
}

static HRESULT WINAPI face_info(IBaseFilter *self, FILTER_INFO *out)
{
	filter *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	lstrcpynW(out->achName, mine->name, ARRAYSIZE(out->achName));
	if ((out->pGraph = mine->graph))
		IFilterGraph_AddRef(out->pGraph);
	return S_OK;
}

static HRESULT WINAPI face_join(IBaseFilter *self, IFilterGraph *graph, const WCHAR *name)
{
	filter *const mine = of_face(self);
	IMediaEventSink *events = NULL;
	if (graph && SUCCEEDED(IFilterGraph_QueryInterface(graph, &IID_IMediaEventSink, (void **)&events)))
		IMediaEventSink_Release(events);
	EnterCriticalSection(&mine->lock);
	mine->graph = graph;
	mine->events = events;
	if (graph)
		lstrcpynW(mine->name, name ? name : L"", ARRAYSIZE(mine->name));
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}

static HRESULT WINAPI face_vendor(IBaseFilter *self, WCHAR **out)
{
	(void)self, (void)out;
	return E_NOTIMPL;
}

static IBaseFilterVtbl face_table = {face_query, face_reference, face_release, face_class, face_stop, face_pause, face_run, face_state, face_set_clock,
	face_clock, face_pins, face_find, face_info, face_join, face_vendor};

void tell_graph(filter *self, LONG code, LONG_PTR first, LONG_PTR second)
{
	IMediaEventSink *events;
	EnterCriticalSection(&self->lock);
	if ((events = self->events))
		IMediaEventSink_AddRef(events);
	LeaveCriticalSection(&self->lock);
	if (events) {
		IMediaEventSink_Notify(events, code, first, second);
		IMediaEventSink_Release(events);
	}
}

filter *make_filter(SIZE_T size, REFCLSID identity, IUnknown *outer, const filter_class *class)
{
	filter *const made = LocalAlloc(LPTR, size);
	if (!made)
		return NULL;
	made->face.lpVtbl = &face_table;
	open_joint(&made->joint, made, outer, find_in_filter, destroy_filter);
	made->class = class;
	made->identity = *identity;
	InitializeCriticalSection(&made->lock);
	return made;
}
