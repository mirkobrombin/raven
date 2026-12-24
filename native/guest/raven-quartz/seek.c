/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the position of a filter graph in its media, and the speed it goes through them at. */
#include "graph.h"

FACE_OF(graph, IMediaSeeking, seeking, query_graph, reference_graph, release_graph)

/* ---- asking the filters ---- */

typedef struct {
	HRESULT (*ask)(IMediaSeeking *seeking, void *context);
	void *context;
	ULONG answered;
	HRESULT status;
} question;

static HRESULT ask_one(graph *self, IBaseFilter *filter, void *context)
{
	question *const asked = context;
	IMediaSeeking *seeking;
	HRESULT status;
	(void)self;
	if (FAILED(IBaseFilter_QueryInterface(filter, &IID_IMediaSeeking, (void **)&seeking)))
		return S_OK;
	status = asked->ask(seeking, asked->context);
	IMediaSeeking_Release(seeking);
	if (SUCCEEDED(status))
		++asked->answered;
	else if (status != E_NOTIMPL)
		asked->status = status;
	return S_OK;
}

/* Succeeds when a filter answered. */
static HRESULT ask(graph *self, HRESULT (*what)(IMediaSeeking *, void *), void *context)
{
	question asked = {what, context, 0, E_NOTIMPL};
	EnterCriticalSection(&self->lock);
	for_filters(self, ask_one, &asked);
	LeaveCriticalSection(&self->lock);
	return asked.answered ? S_OK : asked.status;
}

static HRESULT ask_duration(IMediaSeeking *seeking, void *longest)
{
	LONGLONG one;
	const HRESULT status = IMediaSeeking_GetDuration(seeking, &one);
	if (SUCCEEDED(status))
		*(LONGLONG *)longest = max(*(LONGLONG *)longest, one);
	return status;
}

static HRESULT ask_stop(IMediaSeeking *seeking, void *latest)
{
	LONGLONG one;
	const HRESULT status = IMediaSeeking_GetStopPosition(seeking, &one);
	if (SUCCEEDED(status))
		*(LONGLONG *)latest = max(*(LONGLONG *)latest, one);
	return status;
}

static HRESULT ask_abilities(IMediaSeeking *seeking, void *common)
{
	DWORD one;
	const HRESULT status = IMediaSeeking_GetCapabilities(seeking, &one);
	if (SUCCEEDED(status))
		*(DWORD *)common &= one;
	return status;
}

typedef struct {
	LONGLONG from, stop;
	DWORD how, stop_how;
} move;

static HRESULT ask_move(IMediaSeeking *seeking, void *context)
{
	const move *const wanted = context;
	move given = *wanted;
	return IMediaSeeking_SetPositions(seeking, &given.from, given.how, &given.stop, given.stop_how);
}

static HRESULT ask_rate(IMediaSeeking *seeking, void *rate) { return IMediaSeeking_SetRate(seeking, *(double *)rate); }

/* ---- IMediaSeeking ---- */

static HRESULT WINAPI seeking_abilities(IMediaSeeking *self, DWORD *out)
{
	DWORD common = ~0u;
	HRESULT status;
	if (!out)
		return E_POINTER;
	status = ask(of_seeking(self), ask_abilities, &common);
	*out = SUCCEEDED(status) ? common | AM_SEEKING_CanGetCurrentPos : 0;
	return status;
}
