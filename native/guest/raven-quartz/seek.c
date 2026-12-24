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

static HRESULT WINAPI seeking_check(IMediaSeeking *self, DWORD *asked)
{
	DWORD able, wanted;
	HRESULT status;
	if (!asked)
		return E_POINTER;
	wanted = *asked;
	if (FAILED(status = seeking_abilities(self, &able)))
		return status;
	*asked &= able;
	return *asked == wanted ? S_OK : *asked ? S_FALSE : E_FAIL;
}

static HRESULT WINAPI seeking_supports(IMediaSeeking *self, const GUID *format)
{
	return (void)self, format ? same(format, &TIME_FORMAT_MEDIA_TIME) ? S_OK : S_FALSE : E_POINTER;
}

static HRESULT WINAPI seeking_format(IMediaSeeking *self, GUID *out) { return (void)self, out ? (*out = TIME_FORMAT_MEDIA_TIME, S_OK) : E_POINTER; }

static HRESULT WINAPI seeking_set_format(IMediaSeeking *self, const GUID *format)
{
	return !format ? E_POINTER : seeking_supports(self, format) == S_OK ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI seeking_duration(IMediaSeeking *self, LONGLONG *out)
{
	return out ? (*out = 0, ask(of_seeking(self), ask_duration, out)) : E_POINTER;
}

static HRESULT WINAPI seeking_stop(IMediaSeeking *self, LONGLONG *out) { return out ? (*out = 0, ask(of_seeking(self), ask_stop, out)) : E_POINTER; }

/* The clock goes on after the end, the position does not. */
static HRESULT WINAPI seeking_current(IMediaSeeking *self, LONGLONG *out)
{
	graph *const mine = of_seeking(self);
	LONGLONG stop;
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	*out = position_now(mine);
	LeaveCriticalSection(&mine->lock);
	if (SUCCEEDED(seeking_stop(self, &stop)) && (*out > stop || mine->outcome == EC_COMPLETE))
		*out = stop;
	return S_OK;
}

static HRESULT WINAPI seeking_convert(IMediaSeeking *self, LONGLONG *to, const GUID *target, LONGLONG from, const GUID *source)
{
	(void)self;
	if (!to)
		return E_POINTER;
	if ((target && !same(target, &TIME_FORMAT_MEDIA_TIME)) || (source && !same(source, &TIME_FORMAT_MEDIA_TIME)))
		return E_INVALIDARG;
	*to = from;
	return S_OK;
}

static LONGLONG moved(LONGLONG old, const LONGLONG *given, DWORD how)
{
	switch (how & AM_SEEKING_PositioningBitsMask) {
	case AM_SEEKING_AbsolutePositioning: return *given;
	case AM_SEEKING_RelativePositioning: return old + *given;
	default: return old;
	}
}

/* The filters are held while they move, and the time of the stream starts again with the new place. */
static HRESULT WINAPI seeking_set(IMediaSeeking *self, LONGLONG *current, DWORD how, LONGLONG *stop, DWORD stop_how)
{
	graph *const mine = of_seeking(self);
	const DWORD kind = how & AM_SEEKING_PositioningBitsMask, stop_kind = stop_how & AM_SEEKING_PositioningBitsMask;
	const LONG before = mine->state;
	LONGLONG now, end = 0;
	move wanted;
	HRESULT status;
	if ((kind && !current) || (stop_kind && !stop))
		return E_POINTER;
	if (kind == AM_SEEKING_IncrementalPositioning)
		return E_INVALIDARG;
	seeking_current(self, &now);
	if (stop_kind)
		seeking_stop(self, &end);
	wanted.from = moved(now, current, how);
	wanted.stop = stop_kind == AM_SEEKING_IncrementalPositioning ? wanted.from + *stop : moved(end, stop, stop_how);
	wanted.how = kind ? AM_SEEKING_AbsolutePositioning | (how & AM_SEEKING_SeekToKeyFrame) : AM_SEEKING_NoPositioning;
	wanted.stop_how = stop_kind ? AM_SEEKING_AbsolutePositioning : AM_SEEKING_NoPositioning;
	EnterCriticalSection(&mine->lock);
	if (kind && before == State_Running)
		change_state(mine, State_Paused);
	if (SUCCEEDED(status = ask(mine, ask_move, &wanted)) && kind) {
		mine->from = wanted.from;
		mine->elapsed = 0;
		forget_end(mine);
	}
	if (kind && before == State_Running)
		change_state(mine, State_Running);
	LeaveCriticalSection(&mine->lock);
	if (current && how & AM_SEEKING_ReturnTime)
		*current = wanted.from;
	if (stop && stop_how & AM_SEEKING_ReturnTime)
		*stop = wanted.stop;
	return status;
}

static HRESULT WINAPI seeking_positions(IMediaSeeking *self, LONGLONG *current, LONGLONG *stop)
{
	HRESULT status = S_OK;
	if (current)
		status = seeking_current(self, current);
	return SUCCEEDED(status) && stop ? seeking_stop(self, stop) : status;
}

static HRESULT WINAPI seeking_available(IMediaSeeking *self, LONGLONG *earliest, LONGLONG *latest)
{
	if (earliest)
		*earliest = 0;
	return latest ? seeking_duration(self, latest) : S_OK;
}

static HRESULT WINAPI seeking_set_rate(IMediaSeeking *self, double rate)
{
	graph *const mine = of_seeking(self);
	const LONG before = mine->state;
	LONGLONG now;
	HRESULT status;
	if (rate == 0.0)
		return E_INVALIDARG;
	if (rate == mine->rate)
		return S_OK;
	EnterCriticalSection(&mine->lock);
	seeking_current(self, &now);
	if (before == State_Running)
		change_state(mine, State_Paused);
	if (SUCCEEDED(status = ask(mine, ask_rate, &rate))) {
		mine->rate = rate;
		status = seeking_set(self, &now, AM_SEEKING_AbsolutePositioning, NULL, AM_SEEKING_NoPositioning);
	}
	if (before == State_Running)
		change_state(mine, State_Running);
	LeaveCriticalSection(&mine->lock);
	return status;
}

static HRESULT WINAPI seeking_rate(IMediaSeeking *self, double *out) { return out ? (*out = of_seeking(self)->rate, S_OK) : E_POINTER; }
static HRESULT WINAPI seeking_preroll(IMediaSeeking *self, LONGLONG *out) { return (void)self, out ? (*out = 0, S_OK) : E_POINTER; }

static IMediaSeekingVtbl seeking_table = {seeking_query, seeking_reference, seeking_release, seeking_abilities, seeking_check, seeking_supports,
	seeking_format, seeking_format, seeking_supports, seeking_set_format, seeking_duration, seeking_stop, seeking_current, seeking_convert, seeking_set,
	seeking_positions, seeking_available, seeking_set_rate, seeking_rate, seeking_preroll};

void set_seeking_tables(graph *self) { self->seeking.lpVtbl = &seeking_table; }
