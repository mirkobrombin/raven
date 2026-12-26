/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The filter at the end of the graph, which hands the media of each stream to the samples that wait for it. */
#include "amstream.h"

typedef struct {
	pin pin;
	channel *channel;
} hub_pin;

static channel *channel_of(pin *self) { return ((hub_pin *)self)->channel; }
static hub *hub_of(filter *self) { return CONTAINING_RECORD(self, hub, filter); }

static BOOL pin_accepts(pin *self, const AM_MEDIA_TYPE *type) { return channel_of(self)->class->accepts(channel_of(self), type); }
static HRESULT pin_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out) { return channel_of(self)->class->offer(channel_of(self), index, out); }

static BOOL on_time(const hub *self, REFERENCE_TIME end)
{
	REFERENCE_TIME now;
	if (!self->filter.clock)
		return TRUE;
	IReferenceClock_GetTime(self->filter.clock, &now);
	return now - self->filter.started <= end;
}

/* Waits for a sample of the program; what the media is answered with when none comes. */
static HRESULT wait_for_sample(hub *self, pin *input, channel *owner)
{
	while (!owner->first) {
		if (self->filter.state == State_Stopped)
			return VFW_E_WRONG_STATE;
		if (input->flushing)
			return S_FALSE;
		SleepConditionVariableCS(&self->changed, &self->waiting, 100);
	}
	return S_OK;
}

static HRESULT pin_receive(pin *self, IMediaSample *media)
{
	/* Sound is handed out ahead, as the program plays it itself; it only waits for the film to run. */
	const REFERENCE_TIME at_once = -((REFERENCE_TIME)1 << 61);
	hub *const mine = hub_of(self->owner);
	channel *const owner = channel_of(self);
	const BOOL pictures = same(&self->type.majortype, &MEDIATYPE_Video);
	REFERENCE_TIME start = 0, end = 0;
	const HRESULT timed = IMediaSample_GetTime(media, &start, &end);
	LONG used = 0;
	HRESULT status = wait_pace(&mine->pace, self, pictures && SUCCEEDED(timed) ? start : at_once);
	if (status != S_OK)
		return status;
	if (timed != S_OK)
		end = start;
	EnterCriticalSection(&mine->waiting);
	while (used < IMediaSample_GetActualDataLength(media)) {
		if (owner->flags & AMMSF_NOSTALL && !owner->first)
			break;
		if ((status = wait_for_sample(mine, self, owner)) != S_OK)
			break;
		/* A picture that nobody wanted while it was due is left out, so that the next one is not late as well. */
		if (pictures && timed == S_OK && !on_time(mine, end))
			break;
		status = owner->class->fill(owner, owner->first, media, self->start + start, self->start + end, &used);
		if (status != S_FALSE)
			complete_sample(owner->first, status);
		if (FAILED(status))
			break;
		status = S_OK;
	}
	LeaveCriticalSection(&mine->waiting);
	/* What went wrong with a surface or a buffer is told to the program and does not end the film. */
	return FAILED(status) && status != VFW_E_WRONG_STATE ? S_OK : status;
}

static HRESULT pin_ended(pin *self)
{
	hub *const mine = hub_of(self->owner);
	ULONG index;
	BOOL all = TRUE;
	self->ended = TRUE;
	channel_end(channel_of(self));
	EnterCriticalSection(&mine->waiting);
	for (index = 0; index < mine->count; ++index)
		all = all && (mine->channels[index]->ended || !mine->channels[index]->pin->peer);
	LeaveCriticalSection(&mine->waiting);
	if (all) {
		SetEvent(mine->ended);
		tell_graph(self->owner, EC_COMPLETE, S_OK, (LONG_PTR)&self->owner->face);
	}
	return S_OK;
}

static void wake(hub *self)
{
	change_pace(&self->pace);
	EnterCriticalSection(&self->waiting);
	WakeAllConditionVariable(&self->changed);
	LeaveCriticalSection(&self->waiting);
}

static void pin_flush(pin *self, BOOL begins)
{
	flush_pace(&hub_of(self->owner)->pace, begins);
	if (!begins) {
		channel_of(self)->ended = FALSE;
		ResetEvent(hub_of(self->owner)->ended);
	}
	wake(hub_of(self->owner));
}

static const pin_class hub_pins = {.accepts = pin_accepts, .offer = pin_offer, .receive = pin_receive, .ended = pin_ended, .flush = pin_flush};

/* ---- the filter ---- */

static HRESULT hub_pause(filter *self)
{
	hub *const mine = hub_of(self);
	ULONG index;
	for (index = 0; index < mine->count; ++index) {
		mine->channels[index]->ended = FALSE;
		mine->channels[index]->pin->ended = FALSE;
	}
	ResetEvent(mine->ended);
	return S_OK;
}
static HRESULT hub_run(filter *self, REFERENCE_TIME start) { return (void)start, wake(hub_of(self)), S_OK; }
static HRESULT hub_hold(filter *self) { return wake(hub_of(self)), S_OK; }

/* Whoever waits for a sample hears that none will come. */
static HRESULT hub_stop(filter *self)
{
	hub *const mine = hub_of(self);
	ULONG index;
	EnterCriticalSection(&mine->waiting);
	for (index = 0; index < mine->count; ++index)
		while (mine->channels[index]->first) {
			mine->channels[index]->first->again = FALSE;
			complete_sample(mine->channels[index]->first, MS_E_NOTRUNNING);
		}
	LeaveCriticalSection(&mine->waiting);
	wake(mine);
	return S_OK;
}

static HRESULT hub_query(filter *self, REFIID iid, void **out)
{
	hub *const mine = hub_of(self);
	if (same(iid, &IID_IMediaSeeking) || same(iid, &IID_IMediaPosition))
		return mine->seeking ? IUnknown_QueryInterface(mine->seeking, iid, out) : E_NOINTERFACE;
	*out = same(iid, &IID_IMediaStreamFilter) ? (void *)&mine->face : same(iid, &IID_IAMFilterMiscFlags) ? (void *)&mine->flags : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference_filter(self);
	return S_OK;
}

static void hub_destroy(filter *self)
{
	hub *const mine = hub_of(self);
	while (mine->count) {
		channel *const last = mine->channels[--mine->count];
		last->hub = NULL;
		release_channel(last);
	}
	if (mine->seeking)
		IUnknown_Release(mine->seeking);
	close_pacer(&mine->pace);
	CloseHandle(mine->ended);
	DeleteCriticalSection(&mine->waiting);
}

static const filter_class hub_class = {.pause = hub_pause, .run = hub_run, .hold = hub_hold, .stop = hub_stop, .query = hub_query, .destroy = hub_destroy};

static HRESULT query_hub(hub *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }
static ULONG reference_hub(hub *self) { return reference_filter(&self->filter); }
static ULONG release_hub(hub *self) { return release_filter(&self->filter); }

FACE_OF(hub, IAMFilterMiscFlags, flags, query_hub, reference_hub, release_hub)
static ULONG WINAPI flags_get(IAMFilterMiscFlags *self) { return (void)self, AM_FILTER_MISC_FLAGS_IS_RENDERER; }
static IAMFilterMiscFlagsVtbl flags_table = {flags_query, flags_reference, flags_release, flags_get};

FACE_OF(hub, IMediaStreamFilter, face, query_hub, reference_hub, release_hub)

hub *hub_of_face(IMediaStreamFilter *face) { return of_face(face); }

/* The methods every filter has. */
#define PLAIN(self) (&of_face(self)->filter.face)
static HRESULT WINAPI face_class(IMediaStreamFilter *self, CLSID *out) { return IBaseFilter_GetClassID(PLAIN(self), out); }
static HRESULT WINAPI face_stop(IMediaStreamFilter *self) { return IBaseFilter_Stop(PLAIN(self)); }
static HRESULT WINAPI face_pause(IMediaStreamFilter *self) { return IBaseFilter_Pause(PLAIN(self)); }
static HRESULT WINAPI face_run(IMediaStreamFilter *self, REFERENCE_TIME start) { return IBaseFilter_Run(PLAIN(self), start); }
static HRESULT WINAPI face_state(IMediaStreamFilter *self, DWORD timeout, FILTER_STATE *out) { return IBaseFilter_GetState(PLAIN(self), timeout, out); }
static HRESULT WINAPI face_set_clock(IMediaStreamFilter *self, IReferenceClock *clock) { return IBaseFilter_SetSyncSource(PLAIN(self), clock); }
static HRESULT WINAPI face_clock(IMediaStreamFilter *self, IReferenceClock **out) { return IBaseFilter_GetSyncSource(PLAIN(self), out); }
static HRESULT WINAPI face_pins(IMediaStreamFilter *self, IEnumPins **out) { return IBaseFilter_EnumPins(PLAIN(self), out); }
static HRESULT WINAPI face_find(IMediaStreamFilter *self, const WCHAR *id, IPin **out) { return IBaseFilter_FindPin(PLAIN(self), id, out); }
static HRESULT WINAPI face_info(IMediaStreamFilter *self, FILTER_INFO *out) { return IBaseFilter_QueryFilterInfo(PLAIN(self), out); }
static HRESULT WINAPI face_join(IMediaStreamFilter *self, IFilterGraph *graph, const WCHAR *name) { return IBaseFilter_JoinFilterGraph(PLAIN(self), graph, name); }
static HRESULT WINAPI face_vendor(IMediaStreamFilter *self, WCHAR **out) { return IBaseFilter_QueryVendorInfo(PLAIN(self), out); }

channel *find_channel(hub *self, REFGUID purpose)
{
	ULONG index;
	for (index = 0; index < self->count; ++index)
		if (same(&self->channels[index]->purpose, purpose))
			return self->channels[index];
	return NULL;
}

HRESULT add_channel(hub *self, channel *added)
{
	WCHAR name[2 + 39];
	hub_pin *made;
	if (self->count == ARRAYSIZE(self->channels))
		return E_OUTOFMEMORY;
	if (find_channel(self, &added->purpose))
		return MS_E_PURPOSEID;
	name[0] = 'I';
	StringFromGUID2(&added->purpose, name + 1, 39);
	if (!(made = (hub_pin *)add_pin(&self->filter, sizeof *made, PINDIR_INPUT, name, &hub_pins)))
		return E_OUTOFMEMORY;
	made->channel = added;
	added->pin = &made->pin;
	added->hub = self;
	reference_channel(added);
	self->channels[self->count++] = added;
	return S_OK;
}

/* A stream that the program made itself could only be served through its own pins. */
static HRESULT WINAPI face_add(IMediaStreamFilter *self, IAMMediaStream *stream)
{
	channel *const added = own_channel((IUnknown *)stream);
	return !stream ? E_POINTER : !added ? E_NOTIMPL : added->hub ? E_INVALIDARG : add_channel(of_face(self), added);
}
static HRESULT WINAPI face_stream(IMediaStreamFilter *self, REFMSPID purpose, IMediaStream **out)
{
	channel *const found = purpose ? find_channel(of_face(self), purpose) : NULL;
	if (!out || !purpose)
		return E_POINTER;
	*out = NULL;
	return found ? query_channel(found, &IID_IMediaStream, (void **)out) : MS_E_NOSTREAM;
}
static HRESULT WINAPI face_streams(IMediaStreamFilter *self, LONG index, IMediaStream **out)
{
	hub *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return index < 0 || (ULONG)index >= mine->count ? S_FALSE : query_channel(mine->channels[index], &IID_IMediaStream, (void **)out);
}

/* The filter seeks through the first of its pins that is connected. */
static HRESULT WINAPI face_seeking(IMediaStreamFilter *self, WINBOOL renderer)
{
	hub *const mine = of_face(self);
	ULONG index;
	(void)renderer;
	if (mine->seeking)
		return S_OK;
	for (index = 0; index < mine->count; ++index)
		if (mine->channels[index]->pin->peer)
			return make_pass_through((IUnknown *)&mine->filter.face, &mine->channels[index]->pin->face, &mine->seeking);
	return MS_E_NOSEEKING;
}

HRESULT hub_time(hub *self, STREAM_TIME *out)
{
	IReferenceClock *clock = NULL;
	REFERENCE_TIME now, before = self->count ? self->channels[0]->pin->start : 0;
	*out = before;
	IBaseFilter_GetSyncSource(&self->filter.face, &clock);
	if (!clock)
		return S_FALSE;
	if (self->filter.state == State_Running) {
		IReferenceClock_GetTime(clock, &now);
		*out = before + now - self->filter.started;
	}
	IReferenceClock_Release(clock);
	return S_OK;
}
static HRESULT WINAPI face_to_stream(IMediaStreamFilter *self, REFERENCE_TIME *time)
{
	if (!time)
		return E_POINTER;
	if (of_face(self)->filter.state != State_Running || !of_face(self)->filter.clock)
		return S_FALSE;
	*time -= of_face(self)->filter.started;
	return S_OK;
}
static HRESULT WINAPI face_now(IMediaStreamFilter *self, REFERENCE_TIME *out) { return out ? hub_time(of_face(self), out) : E_POINTER; }
static HRESULT WINAPI face_wait(IMediaStreamFilter *self, REFERENCE_TIME time)
{
	hub *const mine = of_face(self);
	return mine->count ? wait_pace(&mine->pace, mine->channels[0]->pin, time) : S_OK;
}
static HRESULT WINAPI face_flush(IMediaStreamFilter *self, WINBOOL cancel)
{
	if (cancel)
		ResetEvent(of_face(self)->ended);
	return S_OK;
}
static HRESULT WINAPI face_end(IMediaStreamFilter *self)
{
	SetEvent(of_face(self)->ended);
	return S_OK;
}
static IMediaStreamFilterVtbl face_table = {face_query, face_reference, face_release, face_class, face_stop, face_pause, face_run, face_state, face_set_clock,
	face_clock, face_pins, face_find, face_info, face_join, face_vendor, face_add, face_stream, face_streams, face_seeking, face_to_stream, face_now,
	face_wait, face_flush, face_end};

HRESULT make_hub(IUnknown *outer, REFIID iid, void **out)
{
	hub *const made = (hub *)make_filter(sizeof *made, &CLSID_MediaStreamFilter, outer, &hub_class);
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	made->flags.lpVtbl = &flags_table;
	made->ended = CreateEventW(NULL, TRUE, FALSE, NULL);
	InitializeCriticalSection(&made->waiting);
	InitializeConditionVariable(&made->changed);
	open_pacer(&made->pace, &made->filter);
	return hand_over(&made->filter, iid, out);
}
