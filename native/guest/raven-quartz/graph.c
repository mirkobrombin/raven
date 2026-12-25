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

/* A name no other filter has: the one given, or that one with a number. */
static HRESULT choose_name(graph *self, const WCHAR *given, WCHAR *out)
{
	if (given && *given) {
		lstrcpynW(out, given, MAX_FILTER_NAME);
		if (find_name(self, out) < 0)
			return S_OK;
	}
	do {
		WCHAR number[6] = L" 0000";
		ULONG left = ++self->named, digit;
		for (digit = 4; digit; --digit, left /= 10)
			number[digit] = L'0' + left % 10;
		lstrcpynW(out, given && *given ? given : L"Filter", MAX_FILTER_NAME - 5);
		lstrcatW(out, number);
	} while (find_name(self, out) >= 0);
	return given && *given ? VFW_S_DUPLICATE_NAME : S_OK;
}

static HRESULT add(graph *self, IBaseFilter *filter, const WCHAR *name)
{
	member *grown;
	HRESULT status, named;
	WCHAR chosen[MAX_FILTER_NAME];
	if (!filter)
		return E_POINTER;
	if (find_filter(self, filter) >= 0)
		return VFW_E_DUPLICATE_NAME;
	if (!(grown = LocalAlloc(LPTR, (self->count + 1) * sizeof *grown)))
		return E_OUTOFMEMORY;
	named = choose_name(self, name, chosen);
	if (FAILED(status = IBaseFilter_JoinFilterGraph(filter, (IFilterGraph *)&self->face, chosen))) {
		LocalFree(grown);
		return status;
	}
	if (self->clock)
		IBaseFilter_SetSyncSource(filter, self->clock);
	memcpy(grown, self->members, self->count * sizeof *grown);
	grown[self->count].filter = filter;
	lstrcpyW(grown[self->count].name, chosen);
	IBaseFilter_AddRef(filter);
	LocalFree(self->members);
	self->members = grown;
	++self->count;
	++self->changes;
	return named;
}

static void part_pin(IPin *pin)
{
	IPin *peer;
	if (FAILED(IPin_ConnectedTo(pin, &peer)))
		return;
	IPin_Disconnect(peer);
	IPin_Disconnect(pin);
	IPin_Release(peer);
}

static HRESULT remove_filter(graph *self, IBaseFilter *filter)
{
	const LONG index = filter ? find_filter(self, filter) : -1;
	IEnumPins *pins;
	IPin *pin;
	if (index < 0)
		return filter ? VFW_E_NOT_FOUND : E_POINTER;
	if (self->state != State_Stopped)
		IBaseFilter_Stop(filter);
	if (SUCCEEDED(IBaseFilter_EnumPins(filter, &pins))) {
		HRESULT status;
		while ((status = IEnumPins_Next(pins, 1, &pin, NULL)) == S_OK || status == VFW_E_ENUM_OUT_OF_SYNC) {
			if (status != S_OK) {
				IEnumPins_Reset(pins);
				continue;
			}
			part_pin(pin);
			IPin_Release(pin);
		}
		IEnumPins_Release(pins);
	}
	IBaseFilter_SetSyncSource(filter, NULL);
	IBaseFilter_JoinFilterGraph(filter, NULL, NULL);
	memmove(self->members + index, self->members + index + 1, (self->count - index - 1) * sizeof *self->members);
	--self->count;
	++self->changes;
	IBaseFilter_Release(filter);
	return S_OK;
}

void remove_all(graph *self)
{
	while (self->count)
		remove_filter(self, self->members[self->count - 1].filter);
	LocalFree(self->members);
	self->members = NULL;
}

/* ---- going through the filters ---- */

static IBaseFilter *filter_of(IPin *pin)
{
	PIN_INFO info;
	return SUCCEEDED(IPin_QueryPinInfo(pin, &info)) ? info.pFilter : NULL;
}

/* A pin of the filter in one direction, connected or not; the caller releases it. NULL after the last one. */
static IPin *pin_at(IBaseFilter *filter, PIN_DIRECTION wanted, BOOL connected, ULONG index)
{
	IEnumPins *pins;
	IPin *pin, *found = NULL;
	if (FAILED(IBaseFilter_EnumPins(filter, &pins)))
		return NULL;
	while (!found && IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_DIRECTION direction;
		IPin *peer = NULL;
		const BOOL fits = SUCCEEDED(IPin_QueryDirection(pin, &direction)) && direction == wanted &&
			SUCCEEDED(IPin_ConnectedTo(pin, &peer)) == connected;
		if (peer)
			IPin_Release(peer);
		if (fits && !index--)
			found = pin;
		else
			IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return found;
}

static void put_in_order(graph *self, LONG index, BYTE *seen, IBaseFilter **order, ULONG *count)
{
	ULONG at = 0;
	IPin *pin, *peer;
	if (index < 0 || seen[index])
		return;
	seen[index] = 1;
	for (; (pin = pin_at(self->members[index].filter, PINDIR_OUTPUT, TRUE, at)); ++at) {
		if (SUCCEEDED(IPin_ConnectedTo(pin, &peer))) {
			IBaseFilter *const next = filter_of(peer);
			if (next) {
				put_in_order(self, find_filter(self, next), seen, order, count);
				IBaseFilter_Release(next);
			}
			IPin_Release(peer);
		}
		IPin_Release(pin);
	}
	order[(*count)++] = self->members[index].filter;
}

HRESULT for_filters(graph *self, each_filter *act, void *context)
{
	IBaseFilter **const order = LocalAlloc(LPTR, self->count * (sizeof *order + 1) + 1);
	HRESULT status = order ? S_OK : E_OUTOFMEMORY;
	ULONG index, count = 0;
	if (!order)
		return status;
	for (index = 0; index < self->count; ++index)
		put_in_order(self, index, (BYTE *)(order + self->count), order, &count);
	for (index = 0; index < count && SUCCEEDED(status); ++index) {
		const HRESULT one = act(self, order[index], context);
		status = FAILED(one) || status == S_OK ? one : status;
	}
	LocalFree(order);
	return status;
}

HRESULT find_part(graph *self, REFIID iid, void **out)
{
	LONG index;
	HRESULT status = E_NOINTERFACE;
	EnterCriticalSection(&self->lock);
	for (index = (LONG)self->count - 1; index >= 0 && FAILED(status); --index)
		status = IBaseFilter_QueryInterface(self->members[index].filter, iid, out);
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- connecting ---- */

static HRESULT render(graph *self, IPin *pin, BOOL only_existing);

/* Connects the pin to a free input of the filter. */
static HRESULT join_filter(IPin *pin, IBaseFilter *filter)
{
	HRESULT status = VFW_E_CANNOT_CONNECT;
	ULONG index = 0;
	IPin *input;
	for (; FAILED(status) && (input = pin_at(filter, PINDIR_INPUT, FALSE, index)); ++index) {
		status = IPin_Connect(pin, input, NULL);
		IPin_Release(input);
	}
	return status;
}

/* How a stream was rendered, with what is known of the others of the same filter. */
static HRESULT sum_up(HRESULT all, HRESULT one, BOOL first)
{
	const BOOL silent = one == VFW_E_NO_AUDIO_HARDWARE;
	if (first)
		return one;
	if (SUCCEEDED(all) && SUCCEEDED(one))
		return all == S_OK ? one : all;
	if (FAILED(all) && FAILED(one))
		return all;
	return silent || all == VFW_E_NO_AUDIO_HARDWARE ? VFW_S_AUDIO_NOT_RENDERED : VFW_S_PARTIAL_RENDER;
}

/* Renders whatever comes out of a filter; a filter that shows the media itself has nothing more to render. */
static HRESULT render_outputs(graph *self, IBaseFilter *filter, BOOL only_existing)
{
	HRESULT status = S_OK;
	ULONG skipped = 0;
	BOOL first = TRUE;
	IPin *pin;
	while (!self->aborted && (pin = pin_at(filter, PINDIR_OUTPUT, FALSE, skipped))) {
		const HRESULT one = render(self, pin, only_existing);
		if (FAILED(one))
			++skipped;
		status = sum_up(status, one, first);
		first = FALSE;
		IPin_Release(pin);
	}
	return self->aborted ? E_ABORT : status;
}

/* Adds a new filter after the pin and renders what comes out of it; the filter is gone again when that fails. */
static HRESULT render_through(graph *self, IPin *pin, IBaseFilter *filter, const WCHAR *name, BOOL only_existing)
{
	HRESULT status = add(self, filter, name);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = join_filter(pin, filter))) {
		/* A filter that nothing comes out of is one more renderer. */
		IPin *const output = only_existing ? pin_at(filter, PINDIR_OUTPUT, FALSE, 0) : NULL;
		status = only_existing && !output ? VFW_E_CANNOT_RENDER : render_outputs(self, filter, only_existing);
		if (output)
			IPin_Release(output);
	}
	if (FAILED(status))
		remove_filter(self, filter);
	return status;
}

/* The filters every system has for a kind of media. */
static HRESULT own_filter(const AM_MEDIA_TYPE *type, IBaseFilter **out, const WCHAR **name)
{
	if (same(&type->majortype, &MEDIATYPE_Stream)) {
		*name = L"AVI Splitter";
		return make_splitter(&CLSID_AviSplitter, &IID_IBaseFilter, (void **)out);
	}
	if (same(&type->majortype, &MEDIATYPE_Video)) {
		*name = L"Video Renderer";
		return make_video_renderer(&CLSID_VideoRendererDefault, &IID_IBaseFilter, (void **)out);
	}
	if (same(&type->majortype, &MEDIATYPE_Audio)) {
		*name = L"Default DirectSound Device";
		return make_sound_renderer(&IID_IBaseFilter, (void **)out);
	}
	return VFW_E_CANNOT_RENDER;
}

static HRESULT first_type(IPin *pin, AM_MEDIA_TYPE **out)
{
	IEnumMediaTypes *types;
	HRESULT status = IPin_EnumMediaTypes(pin, &types);
	*out = NULL;
	if (FAILED(status))
		return status;
	status = IEnumMediaTypes_Next(types, 1, out, NULL);
	IEnumMediaTypes_Release(types);
	return status;
}

static HRESULT render_registered(graph *self, IPin *pin, const AM_MEDIA_TYPE *type, BOOL only_existing)
{
	HRESULT status = VFW_E_CANNOT_RENDER;
	ULONG index;
	CLSID identity;
	for (index = 0; FAILED(status) && !self->aborted && registered_filter(type, index, &identity) == S_OK; ++index) {
		IBaseFilter *filter;
		if (FAILED(CoCreateInstance(&identity, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&filter)))
			continue;
		status = render_through(self, pin, filter, NULL, only_existing);
		IBaseFilter_Release(filter);
	}
	return status;
}

/* Filters of the graph come first, as a program adds those it wants used; then the system's own, and then those that were installed. */
static HRESULT render(graph *self, IPin *pin, BOOL only_existing)
{
	HRESULT status = VFW_E_CANNOT_RENDER, own;
	IBaseFilter *filter, *const source = filter_of(pin);
	const WCHAR *name;
	AM_MEDIA_TYPE *type;
	LONG index;
	for (index = (LONG)self->count - 1; index >= 0 && FAILED(status); --index) {
		filter = self->members[index].filter;
		if (filter == source || FAILED(join_filter(pin, filter)))
			continue;
		if (FAILED(status = render_outputs(self, filter, only_existing)))
			part_pin(pin);
		index = min(index, (LONG)self->count);
	}
	if (source)
		IBaseFilter_Release(source);
	if (SUCCEEDED(status) || self->aborted || first_type(pin, &type) != S_OK)
		return status;
	if (SUCCEEDED(own = own_filter(type, &filter, &name))) {
		own = render_through(self, pin, filter, name, only_existing);
		IBaseFilter_Release(filter);
	}
	status = FAILED(own) && own != VFW_E_NO_AUDIO_HARDWARE ? render_registered(self, pin, type, only_existing) : own;
	delete_type(type);
	return FAILED(status) && FAILED(own) ? own : status;
}

/* ---- IFilterGraph2 ---- */

FACE_OF(graph, IFilterGraph2, face, query_graph, reference_graph, release_graph)

#define LOCKED(self, call) \
	graph *const mine = of_face(self); \
	HRESULT status; \
	EnterCriticalSection(&mine->lock); \
	status = call; \
	LeaveCriticalSection(&mine->lock); \
	return status

static HRESULT WINAPI face_add(IFilterGraph2 *self, IBaseFilter *filter, LPCWSTR name) { LOCKED(self, add(mine, filter, name)); }
static HRESULT WINAPI face_remove(IFilterGraph2 *self, IBaseFilter *filter) { LOCKED(self, remove_filter(mine, filter)); }
static HRESULT WINAPI face_list(IFilterGraph2 *self, IEnumFilters **out) { return out ? list_filters(of_face(self), 0, out) : E_POINTER; }

static HRESULT WINAPI face_find(IFilterGraph2 *self, LPCWSTR name, IBaseFilter **out)
{
	graph *const mine = of_face(self);
	LONG index;
	if (!name || !out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&mine->lock);
	if ((index = find_name(mine, name)) >= 0) {
		*out = mine->members[index].filter;
		IBaseFilter_AddRef(*out);
	}
	LeaveCriticalSection(&mine->lock);
	return *out ? S_OK : VFW_E_NOT_FOUND;
}

static HRESULT WINAPI face_connect_direct(IFilterGraph2 *self, IPin *from, IPin *to, const AM_MEDIA_TYPE *type)
{
	if (!from || !to)
		return E_POINTER;
	LOCKED(self, mine->state != State_Stopped ? VFW_E_NOT_STOPPED : IPin_Connect(from, to, type));
}

static HRESULT reconnect(IPin *pin, const AM_MEDIA_TYPE *type)
{
	PIN_DIRECTION direction;
	IPin *peer;
	HRESULT status = IPin_ConnectedTo(pin, &peer);
	if (FAILED(status))
		return status;
	IPin_QueryDirection(pin, &direction);
	IPin_Disconnect(peer);
	IPin_Disconnect(pin);
	status = direction == PINDIR_OUTPUT ? IPin_Connect(pin, peer, type) : IPin_Connect(peer, pin, type);
	IPin_Release(peer);
	return status;
}

static HRESULT WINAPI face_reconnect_as(IFilterGraph2 *self, IPin *pin, const AM_MEDIA_TYPE *type)
{
	if (!pin)
		return E_POINTER;
	LOCKED(self, mine->state != State_Stopped ? VFW_E_NOT_STOPPED : reconnect(pin, type));
}

static HRESULT WINAPI face_reconnect(IFilterGraph2 *self, IPin *pin) { return face_reconnect_as(self, pin, NULL); }
static HRESULT WINAPI face_disconnect(IFilterGraph2 *self, IPin *pin) { return (void)self, pin ? IPin_Disconnect(pin) : E_POINTER; }

static HRESULT look_for_clock(graph *self, IBaseFilter *filter, void *out)
{
	(void)self;
	return SUCCEEDED(IBaseFilter_QueryInterface(filter, &IID_IReferenceClock, out)) ? E_ABORT : S_OK;
}

static HRESULT WINAPI face_default_clock(IFilterGraph2 *self)
{
	graph *const mine = of_face(self);
	IReferenceClock *clock = NULL;
	HRESULT status = S_OK;
	EnterCriticalSection(&mine->lock);
	for_filters(mine, look_for_clock, &clock);
	if (clock || SUCCEEDED(status = make_system_clock(&IID_IReferenceClock, (void **)&clock))) {
		set_clock(mine, clock, FALSE);
		IReferenceClock_Release(clock);
	}
	LeaveCriticalSection(&mine->lock);
	return status;
}

/* Straight, or through a filter that is in the graph or was installed for the type. */
static HRESULT join_pins(graph *self, IPin *from, IPin *to)
{
	HRESULT status = IPin_Connect(from, to, NULL);
	IBaseFilter *const target = filter_of(to);
	AM_MEDIA_TYPE *type;
	CLSID identity;
	ULONG index;
	if (SUCCEEDED(status) || status == VFW_E_NOT_STOPPED || status == VFW_E_ALREADY_CONNECTED || status == VFW_E_INVALID_DIRECTION || !target) {
		if (target)
			IBaseFilter_Release(target);
		return status;
	}
	if (first_type(from, &type) == S_OK) {
		for (index = 0; FAILED(status) && !self->aborted; ++index) {
			const BOOL splits = !index && same(&type->majortype, &MEDIATYPE_Stream);
			IBaseFilter *between;
			IPin *pin;
			ULONG at = 0;
			if (splits)
				make_splitter(&CLSID_AviSplitter, &IID_IBaseFilter, (void **)&between);
			else if (registered_filter(type, index - same(&type->majortype, &MEDIATYPE_Stream), &identity) != S_OK)
				break;
			else if (FAILED(CoCreateInstance(&identity, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&between)))
				continue;
			if (SUCCEEDED(add(self, between, splits ? L"AVI Splitter" : NULL))) {
				if (SUCCEEDED(join_filter(from, between)))
					for (; FAILED(status) && (pin = pin_at(between, PINDIR_OUTPUT, FALSE, at)); ++at) {
						status = IPin_Connect(pin, to, NULL);
						IPin_Release(pin);
					}
				if (FAILED(status))
					remove_filter(self, between);
			}
			IBaseFilter_Release(between);
		}
		delete_type(type);
	}
	IBaseFilter_Release(target);
	return FAILED(status) ? VFW_E_CANNOT_CONNECT : status;
}

static HRESULT WINAPI face_connect(IFilterGraph2 *self, IPin *from, IPin *to)
{
	if (!from || !to)
		return E_POINTER;
	of_face(self)->aborted = FALSE;
	LOCKED(self, mine->state != State_Stopped ? VFW_E_NOT_STOPPED : join_pins(mine, from, to));
}

static HRESULT WINAPI face_render_as(IFilterGraph2 *self, IPin *pin, DWORD flags, DWORD *context)
{
	if (!pin || context)
		return pin ? E_INVALIDARG : E_POINTER;
	of_face(self)->aborted = FALSE;
	LOCKED(self, render(mine, pin, flags & AM_RENDEREX_RENDERTOEXISTINGRENDERERS));
}

static HRESULT WINAPI face_render(IFilterGraph2 *self, IPin *pin) { return face_render_as(self, pin, 0, NULL); }

static HRESULT WINAPI face_add_source(IFilterGraph2 *self, LPCWSTR path, LPCWSTR name, IBaseFilter **out)
{
	graph *const mine = of_face(self);
	IFileSourceFilter *file;
	HRESULT status;
	if (!path || !out)
		return E_POINTER;
	*out = NULL;
	if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return VFW_E_NOT_FOUND;
	if (FAILED(status = make_reader(&IID_IBaseFilter, (void **)out)))
		return status;
	if (SUCCEEDED(status = IBaseFilter_QueryInterface(*out, &IID_IFileSourceFilter, (void **)&file))) {
		status = IFileSourceFilter_Load(file, path, NULL);
		IFileSourceFilter_Release(file);
	}
	if (SUCCEEDED(status)) {
		EnterCriticalSection(&mine->lock);
		status = add(mine, *out, name ? name : path);
		LeaveCriticalSection(&mine->lock);
	}
	if (FAILED(status)) {
		IBaseFilter_Release(*out);
		*out = NULL;
	}
	return status;
}

static HRESULT WINAPI face_render_file(IFilterGraph2 *self, LPCWSTR path, LPCWSTR list)
{
	graph *const mine = of_face(self);
	IBaseFilter *source;
	HRESULT status = face_add_source(self, path, NULL, &source);
	(void)list;
	if (FAILED(status))
		return status;
	mine->aborted = FALSE;
	EnterCriticalSection(&mine->lock);
	if (FAILED(status = render_outputs(mine, source, FALSE)))
		remove_filter(mine, source);
	LeaveCriticalSection(&mine->lock);
	IBaseFilter_Release(source);
	return status;
}

static HRESULT WINAPI face_log(IFilterGraph2 *self, DWORD_PTR file) { return (void)self, (void)file, S_OK; }

static HRESULT WINAPI face_abort(IFilterGraph2 *self)
{
	InterlockedExchange(&of_face(self)->aborted, TRUE);
	return S_OK;
}

static HRESULT WINAPI face_continue(IFilterGraph2 *self) { return of_face(self)->aborted ? S_FALSE : S_OK; }

static HRESULT WINAPI face_add_moniker(IFilterGraph2 *self, IMoniker *moniker, IBindCtx *context, LPCWSTR name, IBaseFilter **out)
{
	HRESULT status;
	if (!moniker || !out)
		return E_POINTER;
	if (FAILED(status = IMoniker_BindToObject(moniker, context, NULL, &IID_IBaseFilter, (void **)out)))
		return status;
	if (FAILED(status = face_add(self, *out, name))) {
		IBaseFilter_Release(*out);
		*out = NULL;
	}
	return status;
}

static IFilterGraph2Vtbl face_table = {face_query, face_reference, face_release, face_add, face_remove, face_list, face_find, face_connect_direct,
	face_reconnect, face_disconnect, face_default_clock, face_connect, face_render, face_render_file, face_add_source, face_log, face_abort, face_continue,
	face_add_moniker, face_reconnect_as, face_render_as};

/* ---- the smaller interfaces ---- */

FACE_OF(graph, IGraphVersion, version, query_graph, reference_graph, release_graph)
static HRESULT WINAPI version_get(IGraphVersion *self, LONG *out) { return out ? (*out = of_version(self)->changes, S_OK) : E_POINTER; }
static IGraphVersionVtbl version_table = {version_query, version_reference, version_release, version_get};

FACE_OF(graph, IObjectWithSite, sited, query_graph, reference_graph, release_graph)

static HRESULT WINAPI sited_set(IObjectWithSite *self, IUnknown *site)
{
	graph *const mine = of_sited(self);
	if (site)
		IUnknown_AddRef(site);
	if (mine->site)
		IUnknown_Release(mine->site);
	mine->site = site;
	return S_OK;
}

static HRESULT WINAPI sited_get(IObjectWithSite *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return of_sited(self)->site ? IUnknown_QueryInterface(of_sited(self)->site, iid, out) : E_FAIL;
}

static IObjectWithSiteVtbl sited_table = {sited_query, sited_reference, sited_release, sited_set, sited_get};

void set_builder_tables(graph *self)
{
	self->face.lpVtbl = &face_table;
	self->version.lpVtbl = &version_table;
	self->sited.lpVtbl = &sited_table;
}

HRESULT make_graph(IUnknown *outer, REFIID iid, void **out)
{
	graph *const made = LocalAlloc(LPTR, sizeof *made);
	HRESULT status;
	if (!made)
		return E_OUTOFMEMORY;
	made->inner.lpVtbl = &inner_table;
	set_builder_tables(made);
	set_control_tables(made);
	set_seeking_tables(made);
	set_event_tables(made);
	set_forward_tables(made);
	made->outer = outer ? outer : &made->inner;
	make_seconds(&made->position, made->outer);
	made->references = 1;
	made->rate = 1.0;
	made->completes_itself = TRUE;
	InitializeCriticalSection(&made->lock);
	InitializeCriticalSection(&made->event_lock);
	made->event = CreateEventW(NULL, TRUE, FALSE, NULL);
	made->over = CreateEventW(NULL, TRUE, FALSE, NULL);
	status = inner_query(&made->inner, iid, out);
	inner_release(&made->inner);
	return status;
}
