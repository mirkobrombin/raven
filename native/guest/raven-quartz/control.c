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
