/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: how the filter graph runs, pauses and stops its filters, and the clock they share. */
#include "graph.h"

/* ---- waiting ---- */

DWORD wait_answering(HANDLE handle, DWORD timeout)
{
	const DWORD count = handle != NULL, begun = GetTickCount();
	for (;;) {
		const DWORD gone = GetTickCount() - begun;
		const DWORD left = timeout == INFINITE ? INFINITE : gone < timeout ? timeout - gone : 0;
		const DWORD status = MsgWaitForMultipleObjects(count, &handle, FALSE, left, QS_SENDMESSAGE);
		MSG message;
		if (status != WAIT_OBJECT_0 + count)
			return status;
		PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
	}
}

static HRESULT ask_state(graph *self, IBaseFilter *filter, void *context)
{
	FILTER_STATE state;
	const HRESULT status = IBaseFilter_GetState(filter, 0, &state);
	(void)self;
	if (status == VFW_S_CANT_CUE)
		*(HRESULT *)context = status;
	else if (status == VFW_S_STATE_INTERMEDIATE && *(HRESULT *)context == S_OK)
		*(HRESULT *)context = status;
	return S_OK;
}

HRESULT settle(graph *self, DWORD timeout)
{
	const DWORD begun = GetTickCount();
	for (;;) {
		HRESULT status = S_OK;
		EnterCriticalSection(&self->lock);
		if (self->state != State_Stopped)
			for_filters(self, ask_state, &status);
		LeaveCriticalSection(&self->lock);
		if (status != VFW_S_STATE_INTERMEDIATE || (timeout != INFINITE && GetTickCount() - begun >= timeout))
			return status;
		wait_answering(NULL, 5);
	}
}

/* ---- the clock ---- */

static HRESULT give_clock(graph *self, IBaseFilter *filter, void *clock)
{
	(void)self;
	return IBaseFilter_SetSyncSource(filter, clock), S_OK;
}

void set_clock(graph *self, IReferenceClock *clock, BOOL chosen)
{
	IReferenceClock *const old = self->clock;
	if (clock)
		IReferenceClock_AddRef(clock);
	self->clock = clock;
	self->clock_chosen = chosen;
	for_filters(self, give_clock, clock);
	if (old)
		IReferenceClock_Release(old);
}

/* Without a clock nothing waits, and a graph without one goes by the system's time to know how far it is. */
static REFERENCE_TIME clock_time(const graph *self)
{
	REFERENCE_TIME now;
	if (!self->clock)
		return system_time();
	IReferenceClock_GetTime(self->clock, &now);
	return now;
}

LONGLONG position_now(graph *self)
{
	REFERENCE_TIME since = self->elapsed;
	if (self->state == State_Running)
		since = max(clock_time(self) - self->started, 0);
	return self->from + (LONGLONG)(since * self->rate);
}

/* ---- changing the state ---- */

static HRESULT pause_one(graph *self, IBaseFilter *filter, void *context) { return (void)self, (void)context, IBaseFilter_Pause(filter); }
static HRESULT run_one(graph *self, IBaseFilter *filter, void *context) { return (void)context, IBaseFilter_Run(filter, self->started); }
static HRESULT stop_one(graph *self, IBaseFilter *filter, void *context) { return (void)self, (void)context, IBaseFilter_Stop(filter), S_OK; }

/* Whether the filter shows the media, and will say that it is over. */
static HRESULT count_renderer(graph *self, IBaseFilter *filter, void *context)
{
	IAMFilterMiscFlags *flags;
	IEnumPins *pins;
	IPin *pin, *peer;
	BOOL fed = FALSE, shows = FALSE;
	(void)context;
	if (SUCCEEDED(IBaseFilter_QueryInterface(filter, &IID_IAMFilterMiscFlags, (void **)&flags))) {
		shows = (IAMFilterMiscFlags_GetMiscFlags(flags) & AM_FILTER_MISC_FLAGS_IS_RENDERER) != 0;
		IAMFilterMiscFlags_Release(flags);
	}
	if (!shows || FAILED(IBaseFilter_EnumPins(filter, &pins)))
		return S_OK;
	while (!fed && IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		if ((fed = SUCCEEDED(IPin_ConnectedTo(pin, &peer))))
			IPin_Release(peer);
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	self->renderers += fed;
	return S_OK;
}

static HRESULT seek_back(graph *self, IBaseFilter *filter, void *context)
{
	IMediaSeeking *seeking;
	(void)self;
	if (SUCCEEDED(IBaseFilter_QueryInterface(filter, &IID_IMediaSeeking, (void **)&seeking))) {
		IMediaSeeking_SetPositions(seeking, context, AM_SEEKING_AbsolutePositioning, NULL, AM_SEEKING_NoPositioning);
		IMediaSeeking_Release(seeking);
	}
	return S_OK;
}

static void stop_all(graph *self)
{
	const LONGLONG reached = position_now(self);
	for_filters(self, stop_one, NULL);
	InterlockedExchange(&self->state, State_Stopped);
	self->elapsed = 0;
	self->from = reached;
}

static HRESULT pause_all(graph *self)
{
	HRESULT status;
	if (self->state == State_Running)
		self->elapsed = max(clock_time(self) - self->started, 0);
	else {
		if (!self->clock && !self->clock_chosen)
			IFilterGraph2_SetDefaultSyncSource(&self->face);
		self->renderers = 0;
		for_filters(self, count_renderer, NULL);
		forget_end(self);
		/* A graph that was stopped on the way goes on from there. */
		if (self->from)
			for_filters(self, seek_back, &self->from);
	}
	InterlockedExchange(&self->state, State_Paused);
	status = for_filters(self, pause_one, NULL);
	if (FAILED(status))
		stop_all(self);
	return status;
}

/* The filters have their first samples before the time starts, and a moment to begin. */
static HRESULT run_all(graph *self)
{
	HRESULT status;
	if (self->state == State_Stopped && FAILED(status = pause_all(self)))
		return status;
	settle(self, 5000);
	self->started = clock_time(self) - self->elapsed + (self->elapsed ? 0 : 100000);
	status = for_filters(self, run_one, NULL);
	if (FAILED(status))
		stop_all(self);
	else
		InterlockedExchange(&self->state, State_Running);
	return status;
}

HRESULT change_state(graph *self, FILTER_STATE wanted)
{
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (self->state != (LONG)wanted) {
		if (wanted == State_Stopped)
			stop_all(self);
		else
			status = wanted == State_Running ? run_all(self) : pause_all(self);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- IMediaFilter ---- */
