/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven evr component: the enhanced video renderer, a media sink that passes pictures from its mixer to its presenter; programs may bring
 * either of their own. The presenter keeps the time, and each picture that the mixer gives away makes room for the next. */
#include "../raven-mf/sink.h"
#include "evr.h"

/* A picture or a marker that the mixer has yet to take. */
typedef struct item {
	struct item *next;
	IMFSample *sample;
	BOOL ends;
	PROPVARIANT context;
} item;

typedef struct {
	IMFVideoRenderer renderer;
	IMediaEventSink notices;
	IMFTopologyServiceLookup lookup;
	single_sink *sink;
	CRITICAL_SECTION lock;
	IMFTransform *mixer;
	IMFVideoPresenter *presenter;
	IMFPresentationClock *clock;
	item *first, *last;
	/* The end that the presenter has been told of. */
	item *ending;
	MFCLOCK_STATE state;
	BOOL typed, streaming, prerolling;
	/* A picture is on its way; the mixer has room for one more. */
	BOOL asked, wants;
	/* No picture follows the last one. */
	BOOL complete;
	/* One thread passes pictures on; `again` tells it to look once more. */
	BOOL busy, again;
	/* The parts may look services up only while they are given them. */
	DWORD giver;
} renderer;

static ULONG reference(renderer *self) { return reference_sink(self->sink); }
static ULONG release(renderer *self) { return release_sink(self->sink); }

static HRESULT query(renderer *self, REFIID iid, void **out)
{
	return IMFMediaSink_QueryInterface(face_of_sink(self->sink), iid, out);
}

#define FACE(iface, member) FACE_OF(renderer, iface, member, query)

static void say(renderer *self, MediaEventType type, HRESULT status, const PROPVARIANT *value)
{
	IMFMediaEventQueue_QueueEventParamVar(events_of_sink(self->sink), type, &GUID_NULL, status, value);
}

static void free_item(item *old)
{
	if (old->sample)
		IMFSample_Release(old->sample);
	PropVariantClear(&old->context);
	LocalFree(old);
}

static void report(renderer *self, item *marker, HRESULT status)
{
	say(self, MEStreamSinkMarker, status, &marker->context);
	free_item(marker);
}

/* ---- pictures, with the lock held ---- */

static void ask(renderer *self)
{
	if (!self->wants || self->asked || self->complete || self->first || self->ending || !self->typed || (self->state != MFCLOCK_STATE_RUNNING && !self->prerolling))
		return;
	self->wants = FALSE;
	self->asked = TRUE;
	say(self, MEStreamSinkRequestSample, S_OK, NULL);
}

static void preroll_done(renderer *self)
{
	if (self->prerolling) {
		self->prerolling = FALSE;
		say(self, MEStreamSinkPrerolled, S_OK, NULL);
	}
}

static void drop_all(renderer *self)
{
	if (self->ending)
		report(self, self->ending, E_ABORT);
	self->ending = NULL;
	while (self->first) {
		item *const old = self->first;
		self->first = old->next;
		if (old->sample)
			free_item(old);
		else
			report(self, old, E_ABORT);
	}
	self->last = NULL;
}

/* Passes the first item on, without the lock meanwhile. FALSE when the mixer is full or nothing is left. */
static BOOL pass(renderer *self)
{
	item *const head = self->first;
	IMFTransform *const mixer = self->mixer;
	IMFVideoPresenter *const shows = self->presenter;
	HRESULT status;
	if (!head || !mixer || !shows || self->ending)
		return FALSE;
	if (!(self->first = head->next))
		self->last = NULL;
	if (!head->sample && !head->ends) {
		report(self, head, S_OK);
		return TRUE;
	}
	if (head->ends)
		self->ending = head;
	IMFTransform_AddRef(mixer);
	IMFVideoPresenter_AddRef(shows);
	LeaveCriticalSection(&self->lock);
	if (head->ends)
		status = IMFVideoPresenter_ProcessMessage(shows, MFVP_MESSAGE_ENDOFSTREAM, 0);
	else if (SUCCEEDED(status = IMFTransform_ProcessInput(mixer, 0, head->sample, 0)))
		IMFVideoPresenter_ProcessMessage(shows, MFVP_MESSAGE_PROCESSINPUTNOTIFY, 0);
	IMFTransform_Release(mixer);
	IMFVideoPresenter_Release(shows);
	EnterCriticalSection(&self->lock);
	if (head->ends) {
		preroll_done(self);
		return FALSE;
	}
	if (status == MF_E_NOTACCEPTING) {
		if (!(head->next = self->first))
			self->last = head;
		self->first = head;
		return FALSE;
	}
	free_item(head);
	if (FAILED(status)) {
		say(self, MEError, status, NULL);
		return FALSE;
	}
	preroll_done(self);
	return TRUE;
}

static void deliver(renderer *self)
{
	EnterCriticalSection(&self->lock);
	self->again = TRUE;
	if (!self->busy) {
		self->busy = TRUE;
		while (self->again) {
			self->again = FALSE;
			while (pass(self))
				;
		}
		self->busy = FALSE;
	}
	ask(self);
	LeaveCriticalSection(&self->lock);
}

/* ---- its mixer and its presenter ---- */

static HRESULT lookup_client(IUnknown *part, IMFTopologyServiceLookupClient **out)
{
	return IUnknown_QueryInterface(part, &IID_IMFTopologyServiceLookupClient, (void **)out);
}

static void take_services(IUnknown *part)
{
	IMFTopologyServiceLookupClient *client;
	if (FAILED(lookup_client(part, &client)))
		return;
	IMFTopologyServiceLookupClient_ReleaseServicePointers(client);
	IMFTopologyServiceLookupClient_Release(client);
}

static HRESULT give_services(renderer *self, IUnknown *part)
{
	IMFTopologyServiceLookupClient *client;
	HRESULT status;
	if (FAILED(status = lookup_client(part, &client)))
		return status;
	self->giver = GetCurrentThreadId();
	status = IMFTopologyServiceLookupClient_InitServicePointers(client, &self->lookup);
	self->giver = 0;
	IMFTopologyServiceLookupClient_Release(client);
	return status;
}

static void drop_parts(renderer *self)
{
	IMFTransform *mixer;
	IMFVideoPresenter *shows;
	EnterCriticalSection(&self->lock);
	mixer = self->mixer;
	shows = self->presenter;
	self->mixer = NULL;
	self->presenter = NULL;
	self->typed = FALSE;
	LeaveCriticalSection(&self->lock);
	if (mixer) {
		take_services((IUnknown *)mixer);
		IMFTransform_Release(mixer);
	}
	if (shows) {
		take_services((IUnknown *)shows);
		IMFVideoPresenter_Release(shows);
	}
}

static HRESULT device_of(IUnknown *part, IID *out)
{
	IMFVideoDeviceID *device;
	HRESULT status = IUnknown_QueryInterface(part, &IID_IMFVideoDeviceID, (void **)&device);
	if (SUCCEEDED(status)) {
		status = IMFVideoDeviceID_GetDeviceID(device, out);
		IMFVideoDeviceID_Release(device);
	}
	return status;
}

static HRESULT set_parts(renderer *self, IMFTransform *mixer, IMFVideoPresenter *shows)
{
	IID mixes, presents;
	HRESULT status;
	if (self->typed)
		return MF_E_INVALIDREQUEST;
	if (mixer)
		IMFTransform_AddRef(mixer);
	else if (FAILED(status = make_mixer(&mixer)))
		return status;
	if (shows)
		IMFVideoPresenter_AddRef(shows);
	else if (FAILED(status = make_presenter(&shows))) {
		IMFTransform_Release(mixer);
		return status;
	}
	if (FAILED(status = device_of((IUnknown *)mixer, &mixes)) || FAILED(status = device_of((IUnknown *)shows, &presents)) ||
		FAILED(status = same(&mixes, &presents) ? S_OK : MF_E_INVALIDREQUEST)) {
		IMFTransform_Release(mixer);
		IMFVideoPresenter_Release(shows);
		return status;
	}
	drop_parts(self);
	EnterCriticalSection(&self->lock);
	self->mixer = mixer;
	self->presenter = shows;
	LeaveCriticalSection(&self->lock);
	if (FAILED(status = give_services(self, (IUnknown *)mixer)) || FAILED(status = give_services(self, (IUnknown *)shows)))
		drop_parts(self);
	return status;
}

/* A renderer that was not told which parts to use has its own. */
static HRESULT need_parts(renderer *self) { return self->mixer ? S_OK : set_parts(self, NULL, NULL); }

FACE(IMFVideoRenderer, renderer)

static HRESULT WINAPI renderer_initialize(IMFVideoRenderer *self, IMFTransform *mixer, IMFVideoPresenter *shows)
{
	return set_parts(of_renderer(self), mixer, shows);
}

static IMFVideoRendererVtbl renderer_table = {renderer_query, renderer_reference, renderer_release, renderer_initialize};

FACE(IMediaEventSink, notices)

static HRESULT WINAPI notices_notify(IMediaEventSink *face, LONG code, LONG_PTR first, LONG_PTR second)
{
	renderer *const self = of_notices(face);
	if (code == EC_SAMPLE_NEEDED) {
		EnterCriticalSection(&self->lock);
		self->wants = TRUE;
		LeaveCriticalSection(&self->lock);
		deliver(self);
	} else if (code == EC_COMPLETE) {
		EnterCriticalSection(&self->lock);
		if (self->ending)
			report(self, self->ending, S_OK);
		self->ending = NULL;
		LeaveCriticalSection(&self->lock);
		deliver(self);
	} else if (code == EC_ERRORABORT)
		say(self, MEError, (HRESULT)first, NULL);
	return S_OK;
}

static IMediaEventSinkVtbl notices_table = {notices_query, notices_reference, notices_release, notices_notify};

FACE(IMFTopologyServiceLookup, lookup)

static HRESULT WINAPI lookup_service(IMFTopologyServiceLookup *face, MF_SERVICE_LOOKUP_TYPE kind, DWORD index, REFGUID service, REFIID iid, void **out, DWORD *count)
{
	renderer *const self = of_lookup(face);
	IUnknown *found = NULL;
	HRESULT status;
	if (!out || !count)
		return E_POINTER;
	if (!*count)
		return E_INVALIDARG;
	*out = NULL;
	if (self->giver != GetCurrentThreadId())
		return MF_E_NOTACCEPTING;
	if (same(service, &MR_VIDEO_MIXER_SERVICE))
		found = (IUnknown *)self->mixer;
	else if (!same(service, &MR_VIDEO_RENDER_SERVICE))
		return MF_E_UNSUPPORTED_SERVICE;
	else if (same(iid, &IID_IMediaEventSink))
		found = (IUnknown *)&self->notices;
	else if (same(iid, &IID_IMFClock) || same(iid, &IID_IMFPresentationClock)) {
		if (!self->clock)
			return E_NOINTERFACE;
		found = (IUnknown *)self->clock;
	}
	status = found ? IUnknown_QueryInterface(found, iid, out) : query(self, iid, out);
	if (SUCCEEDED(status))
		*count = 1;
	return status;
}

static IMFTopologyServiceLookupVtbl lookup_table = {lookup_query, lookup_reference, lookup_release, lookup_service};

/* ---- what the sink does ---- */

static HRESULT extra(void *owner, REFIID iid, void **out)
{
	renderer *const self = owner;
	*out = same(iid, &IID_IMFVideoRenderer) ? (void *)&self->renderer : same(iid, &IID_IMediaEventSink) ? (void *)&self->notices : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

static HRESULT service(void *owner, REFGUID wanted, REFIID iid, void **out)
{
	renderer *const self = owner;
	IUnknown *part;
	IMFGetService *services;
	HRESULT status = need_parts(self);
	if (FAILED(status))
		return status;
	if (same(wanted, &MR_VIDEO_RENDER_SERVICE) && same(iid, &IID_IMFVideoRenderer))
		return extra(self, iid, out);
	part = same(wanted, &MR_VIDEO_MIXER_SERVICE) ? (IUnknown *)self->mixer : (IUnknown *)self->presenter;
	if (SUCCEEDED(IUnknown_QueryInterface(part, &IID_IMFGetService, (void **)&services))) {
		status = IMFGetService_GetService(services, wanted, iid, out);
		IMFGetService_Release(services);
		return status;
	}
	return same(wanted, &MR_VIDEO_MIXER_SERVICE) || same(wanted, &MR_VIDEO_RENDER_SERVICE) ? IUnknown_QueryInterface(part, iid, out) : MF_E_UNSUPPORTED_SERVICE;
}

static HRESULT major(void *owner, GUID *out)
{
	*out = MFMediaType_Video;
	return S_OK;
}

static HRESULT supports(void *owner, IMFMediaType *type)
{
	renderer *const self = owner;
	const HRESULT status = need_parts(self);
	return FAILED(status) ? status : IMFTransform_SetInputType(self->mixer, 0, type, MFT_SET_TYPE_TEST_ONLY);
}

static HRESULT set_type(void *owner, IMFMediaType *type)
{
	renderer *const self = owner;
	HRESULT status = need_parts(self);
	if (FAILED(status) || FAILED(status = IMFTransform_SetInputType(self->mixer, 0, type, 0)))
		return status;
	status = IMFVideoPresenter_ProcessMessage(self->presenter, MFVP_MESSAGE_INVALIDATEMEDIATYPE, 0);
	EnterCriticalSection(&self->lock);
	self->typed = SUCCEEDED(status);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT push(renderer *self, item *added)
{
	EnterCriticalSection(&self->lock);
	if (added->sample)
		self->asked = self->complete = FALSE;
	self->complete |= added->ends;
	if (self->last)
		self->last->next = added;
	else
		self->first = added;
	self->last = added;
	LeaveCriticalSection(&self->lock);
	deliver(self);
	return S_OK;
}

static HRESULT add(void *owner, IMFSample *sample)
{
	renderer *const self = owner;
	item *added;
	if (!self->typed)
		return MF_E_NOT_INITIALIZED;
	if (!(added = LocalAlloc(LPTR, sizeof *added)))
		return E_OUTOFMEMORY;
	added->sample = sample;
	IMFSample_AddRef(sample);
	return push(self, added);
}

static HRESULT mark(void *owner, BOOL ends, const PROPVARIANT *context)
{
	item *const added = LocalAlloc(LPTR, sizeof *added);
	HRESULT status;
	if (!added)
		return E_OUTOFMEMORY;
	added->ends = ends;
	if (context && FAILED(status = PropVariantCopy(&added->context, context))) {
		free_item(added);
		return status;
	}
	return push(owner, added);
}

/* Forgets the pictures of the mixer and, as told, of the presenter. */
static void empty(renderer *self, BOOL presented)
{
	EnterCriticalSection(&self->lock);
	drop_all(self);
	self->complete = FALSE;
	LeaveCriticalSection(&self->lock);
	if (!self->mixer)
		return;
	IMFTransform_ProcessMessage(self->mixer, MFT_MESSAGE_COMMAND_FLUSH, 0);
	if (presented)
		IMFVideoPresenter_ProcessMessage(self->presenter, MFVP_MESSAGE_FLUSH, 0);
}

static HRESULT flush(void *owner)
{
	renderer *const self = owner;
	empty(self, TRUE);
	EnterCriticalSection(&self->lock);
	self->wants = TRUE;
	ask(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT stream(renderer *self, BOOL on)
{
	HRESULT status = need_parts(self);
	if (FAILED(status) || on == self->streaming)
		return status;
	self->streaming = on;
	IMFTransform_ProcessMessage(self->mixer, on ? MFT_MESSAGE_NOTIFY_BEGIN_STREAMING : MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
	return IMFVideoPresenter_ProcessMessage(self->presenter, on ? MFVP_MESSAGE_BEGINSTREAMING : MFVP_MESSAGE_ENDSTREAMING, 0);
}

static HRESULT preroll(void *owner)
{
	renderer *const self = owner;
	const HRESULT status = stream(self, TRUE);
	if (FAILED(status))
		return status;
	EnterCriticalSection(&self->lock);
	/* What was asked for before may never come. */
	self->asked = FALSE;
	self->prerolling = self->wants = TRUE;
	ask(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static void set_clock(void *owner, IMFPresentationClock *clock)
{
	renderer *const self = owner;
	IMFPresentationClock *old;
	EnterCriticalSection(&self->lock);
	old = self->clock;
	if ((self->clock = clock))
		IMFPresentationClock_AddRef(clock);
	LeaveCriticalSection(&self->lock);
	if (old)
		IMFPresentationClock_Release(old);
	if (self->mixer) {
		take_services((IUnknown *)self->mixer);
		take_services((IUnknown *)self->presenter);
		give_services(self, (IUnknown *)self->mixer);
		give_services(self, (IUnknown *)self->presenter);
	}
}

static HRESULT enter_state(renderer *self, MFCLOCK_STATE state, MediaEventType said, BOOL again)
{
	EnterCriticalSection(&self->lock);
	self->state = state;
	/* What was asked for before a jump may never come. */
	if (again) {
		self->asked = FALSE;
		self->wants = TRUE;
	}
	say(self, said, S_OK, NULL);
	ask(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT start(void *owner, MFTIME moment, LONGLONG offset)
{
	renderer *const self = owner;
	const BOOL jumps = offset != PRESENTATION_CURRENT_POSITION;
	HRESULT status = stream(self, TRUE);
	if (FAILED(status) || FAILED(status = IMFVideoPresenter_OnClockStart(self->presenter, moment, offset)))
		return status;
	return jumps || self->state != MFCLOCK_STATE_RUNNING ? enter_state(self, MFCLOCK_STATE_RUNNING, MEStreamSinkStarted, jumps) : S_OK;
}

static HRESULT stop(void *owner, MFTIME moment)
{
	renderer *const self = owner;
	if (self->state == MFCLOCK_STATE_STOPPED)
		return S_OK;
	empty(self, FALSE);
	IMFVideoPresenter_OnClockStop(self->presenter, moment);
	stream(self, FALSE);
	EnterCriticalSection(&self->lock);
	self->prerolling = self->wants = self->asked = FALSE;
	LeaveCriticalSection(&self->lock);
	return enter_state(self, MFCLOCK_STATE_STOPPED, MEStreamSinkStopped, FALSE);
}

static HRESULT pause_rendering(void *owner, MFTIME moment)
{
	renderer *const self = owner;
	if (self->state != MFCLOCK_STATE_RUNNING)
		return MF_E_INVALID_STATE_TRANSITION;
	IMFVideoPresenter_OnClockPause(self->presenter, moment);
	return enter_state(self, MFCLOCK_STATE_PAUSED, MEStreamSinkPaused, FALSE);
}

static HRESULT restart(void *owner, MFTIME moment)
{
	renderer *const self = owner;
	if (self->state != MFCLOCK_STATE_PAUSED)
		return MF_E_INVALID_STATE_TRANSITION;
	IMFVideoPresenter_OnClockRestart(self->presenter, moment);
	return enter_state(self, MFCLOCK_STATE_RUNNING, MEStreamSinkStarted, FALSE);
}

static HRESULT set_rate(void *owner, MFTIME moment, float rate)
{
	renderer *const self = owner;
	return self->presenter ? IMFVideoPresenter_OnClockSetRate(self->presenter, moment, rate) : S_OK;
}

static void end(void *owner)
{
	renderer *const self = owner;
	if (self->state != MFCLOCK_STATE_STOPPED)
		stop(self, 0);
	EnterCriticalSection(&self->lock);
	drop_all(self);
	LeaveCriticalSection(&self->lock);
	drop_parts(self);
	if (self->clock)
		IMFPresentationClock_Release(self->clock);
	self->clock = NULL;
}

static void free_renderer(void *owner)
{
	renderer *const self = owner;
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

static const sink_operations operations = {
	.query = extra, .service = service, .major = major, .supports = supports, .set_type = set_type, .add = add, .mark = mark, .flush = flush, .preroll = preroll,
	.set_clock = set_clock, .start = start, .stop = stop, .pause = pause_rendering, .restart = restart, .rate = set_rate, .end = end, .free = free_renderer
};

EXPORT HRESULT WINAPI MFCreateVideoRenderer(REFIID iid, void **out)
{
	renderer *self;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(self = LocalAlloc(LPTR, sizeof *self)))
		return E_OUTOFMEMORY;
	if (FAILED(status = make_sink(&operations, MEDIASINK_CLOCK_REQUIRED | MEDIASINK_CAN_PREROLL | MEDIASINK_FIXED_STREAMS, &self->sink))) {
		LocalFree(self);
		return status;
	}
	self->renderer.lpVtbl = &renderer_table;
	self->notices.lpVtbl = &notices_table;
	self->lookup.lpVtbl = &lookup_table;
	self->state = MFCLOCK_STATE_STOPPED;
	InitializeCriticalSection(&self->lock);
	own_sink(self->sink, self);
	status = query(self, iid, out);
	release(self);
	return status;
}

/* ---- the parts by themselves ---- */

static HRESULT give_part(IUnknown *part, REFIID iid, void **out)
{
	const HRESULT status = IUnknown_QueryInterface(part, iid, out);
	IUnknown_Release(part);
	return status;
}

/* Neither part can be inside another object, nor work with another device. */
static HRESULT check_part(IUnknown *owner, REFIID device, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return owner ? CLASS_E_NOAGGREGATION : device && same(device, &IID_IDirect3DDevice9) ? S_OK : E_INVALIDARG;
}

EXPORT HRESULT WINAPI MFCreateVideoMixer(IUnknown *owner, REFIID device, REFIID iid, void **out)
{
	IMFTransform *mixer;
	HRESULT status;
	if (FAILED(status = check_part(owner, device, out)) || FAILED(status = make_mixer(&mixer)))
		return status;
	return give_part((IUnknown *)mixer, iid, out);
}

EXPORT HRESULT WINAPI MFCreateVideoPresenter(IUnknown *owner, REFIID device, REFIID iid, void **out)
{
	IMFVideoPresenter *shows;
	HRESULT status;
	if (FAILED(status = check_part(owner, device, out)) || FAILED(status = make_presenter(&shows)))
		return status;
	return give_part((IUnknown *)shows, iid, out);
}

EXPORT HRESULT WINAPI MFCreateVideoMixerAndPresenter(IUnknown *mixer_owner, IUnknown *presenter_owner, REFIID mixer_iid, void **mixer, REFIID presenter_iid, void **shows)
{
	HRESULT status;
	if (!mixer || !shows)
		return E_POINTER;
	*shows = NULL;
	if (FAILED(status = MFCreateVideoMixer(mixer_owner, &IID_IDirect3DDevice9, mixer_iid, mixer)))
		return status;
	if (FAILED(status = MFCreateVideoPresenter(presenter_owner, &IID_IDirect3DDevice9, presenter_iid, shows))) {
		IUnknown_Release((IUnknown *)*mixer);
		*mixer = NULL;
	}
	return status;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
