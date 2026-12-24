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
