/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter graph, which holds filters and connects them. */
#include "graph.h"

/* ---- identity ---- */

static graph *of_inner(IUnknown *self) { return CONTAINING_RECORD(self, graph, inner); }

static HRESULT WINAPI inner_query(IUnknown *self, REFIID iid, void **out)
{
	graph *const mine = of_inner(self);
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) ? (void *)&mine->inner :
		same(iid, &IID_IFilterGraph) || same(iid, &IID_IGraphBuilder) || same(iid, &IID_IFilterGraph2) ? (void *)&mine->face :
		same(iid, &IID_IMediaFilter) || same(iid, &IID_IPersist) ? (void *)&mine->whole :
		same(iid, &IID_IMediaControl) || same(iid, &IID_IDispatch) ? (void *)&mine->control :
		same(iid, &IID_IMediaEvent) || same(iid, &IID_IMediaEventEx) ? (void *)&mine->events :
		same(iid, &IID_IMediaEventSink) ? (void *)&mine->sink : same(iid, &IID_IMediaSeeking) ? (void *)&mine->seeking :
		same(iid, &IID_IMediaPosition) ? (void *)&mine->position.position : same(iid, &IID_IVideoWindow) ? (void *)&mine->window :
		same(iid, &IID_IBasicVideo) || same(iid, &IID_IBasicVideo2) ? (void *)&mine->picture : same(iid, &IID_IBasicAudio) ? (void *)&mine->sound :
		same(iid, &IID_IGraphVersion) ? (void *)&mine->version : same(iid, &IID_IObjectWithSite) ? (void *)&mine->sited : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef((IUnknown *)*out);
	return S_OK;
}

static ULONG WINAPI inner_reference(IUnknown *self) { return InterlockedIncrement(&of_inner(self)->references); }

static ULONG WINAPI inner_release(IUnknown *self)
{
	graph *const mine = of_inner(self);
	const ULONG left = InterlockedDecrement(&mine->references);
	if (left)
		return left;
	/* The filters may still ask the graph for something while they go. */
	mine->references = 1 << 30;
	change_state(mine, State_Stopped);
	set_clock(mine, NULL, FALSE);
	remove_all(mine);
	drop_events(mine);
	if (mine->site)
		IUnknown_Release(mine->site);
	CloseHandle(mine->event);
	CloseHandle(mine->over);
	DeleteCriticalSection(&mine->event_lock);
	DeleteCriticalSection(&mine->lock);
	LocalFree(mine);
	return 0;
}

static IUnknownVtbl inner_table = {inner_query, inner_reference, inner_release};

HRESULT query_graph(graph *self, REFIID iid, void **out) { return IUnknown_QueryInterface(self->outer, iid, out); }
ULONG reference_graph(graph *self) { return IUnknown_AddRef(self->outer); }
ULONG release_graph(graph *self) { return IUnknown_Release(self->outer); }

/* ---- lists of the filters ---- */

typedef struct {
	IEnumFilters face;
	LONG references;
	graph *owner;
	ULONG at, changes;
} filter_list;

static HRESULT list_filters(graph *owner, ULONG at, IEnumFilters **out);

static ULONG reference_list(filter_list *self) { return InterlockedIncrement(&self->references); }

static ULONG release_list(filter_list *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		release_graph(self->owner);
		LocalFree(self);
	}
	return left;
}

static HRESULT query_list(filter_list *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IEnumFilters) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference_list(self);
	return S_OK;
}

static filter_list *of_list(IEnumFilters *self) { return CONTAINING_RECORD(self, filter_list, face); }
static HRESULT WINAPI list_query(IEnumFilters *self, REFIID iid, void **out) { return query_list(of_list(self), iid, out); }
static ULONG WINAPI list_reference(IEnumFilters *self) { return reference_list(of_list(self)); }
static ULONG WINAPI list_release(IEnumFilters *self) { return release_list(of_list(self)); }

/* The filter that was added last comes first. */
static HRESULT WINAPI list_next(IEnumFilters *self, ULONG wanted, IBaseFilter **out, ULONG *given)
{
	filter_list *const mine = of_list(self);
	HRESULT status = S_OK;
	ULONG count = 0;
	if (!out || (wanted > 1 && !given))
		return out ? E_INVALIDARG : E_POINTER;
	EnterCriticalSection(&mine->owner->lock);
	if (mine->changes != mine->owner->changes)
		status = VFW_E_ENUM_OUT_OF_SYNC;
	else
		for (; count < wanted && mine->at < mine->owner->count; ++count) {
			out[count] = mine->owner->members[mine->owner->count - ++mine->at].filter;
			IBaseFilter_AddRef(out[count]);
		}
	LeaveCriticalSection(&mine->owner->lock);
	if (given)
		*given = count;
	return FAILED(status) ? status : count == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_skip(IEnumFilters *self, ULONG count)
{
	filter_list *const mine = of_list(self);
	if (count > mine->owner->count - min(mine->at, mine->owner->count))
		return S_FALSE;
	mine->at += count;
	return S_OK;
}

static HRESULT WINAPI list_reset(IEnumFilters *self)
{
	of_list(self)->at = 0;
	of_list(self)->changes = of_list(self)->owner->changes;
	return S_OK;
}

static HRESULT WINAPI list_clone(IEnumFilters *self, IEnumFilters **out)
{
	return out ? list_filters(of_list(self)->owner, of_list(self)->at, out) : E_POINTER;
}

static IEnumFiltersVtbl list_table = {list_query, list_reference, list_release, list_next, list_skip, list_reset, list_clone};

static HRESULT list_filters(graph *owner, ULONG at, IEnumFilters **out)
{
	filter_list *const made = LocalAlloc(LPTR, sizeof *made);
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &list_table;
	made->references = 1;
	made->owner = owner;
	made->at = at;
	made->changes = owner->changes;
	reference_graph(owner);
	*out = &made->face;
	return S_OK;
}

/* ---- adding and removing ---- */

static LONG find_filter(const graph *self, const IBaseFilter *filter)
{
	LONG index;
	for (index = (LONG)self->count - 1; index >= 0 && self->members[index].filter != filter; --index)
		;
	return index;
}

static LONG find_name(const graph *self, const WCHAR *name)
{
	LONG index;
	for (index = (LONG)self->count - 1; index >= 0 && lstrcmpW(self->members[index].name, name); --index)
		;
	return index;
}
