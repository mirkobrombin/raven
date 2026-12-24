/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: positions in seconds, over the seeking of the object they belong to. */
#include "quartz.h"

static HRESULT query_outer(seconds *self, REFIID iid, void **out) { return IUnknown_QueryInterface(self->outer, iid, out); }
static ULONG reference_outer(seconds *self) { return IUnknown_AddRef(self->outer); }
static ULONG release_outer(seconds *self) { return IUnknown_Release(self->outer); }

FACE_OF(seconds, IMediaPosition, position, query_outer, reference_outer, release_outer)
NO_DISPATCH(IMediaPosition, position)

/* The seeking of the whole object. */
static HRESULT open_seeking(IMediaPosition *self, IMediaSeeking **out) { return IMediaPosition_QueryInterface(self, &IID_IMediaSeeking, (void **)out); }

#define SECONDS(name, method) \
static HRESULT WINAPI position_##name(IMediaPosition *self, REFTIME *out) \
{ \
	IMediaSeeking *seeking; \
	LONGLONG time; \
	HRESULT status; \
	if (!out) \
		return E_POINTER; \
	if (FAILED(status = open_seeking(self, &seeking))) \
		return status; \
	if (SUCCEEDED(status = IMediaSeeking_##method(seeking, &time))) \
		*out = time / 10000000.0; \
	IMediaSeeking_Release(seeking); \
	return status; \
}
SECONDS(duration, GetDuration)
SECONDS(get, GetCurrentPosition)
SECONDS(stop, GetStopPosition)
SECONDS(preroll, GetPreroll)

static HRESULT move(IMediaPosition *self, REFTIME seconds, BOOL stop)
{
	LONGLONG time = (LONGLONG)(seconds * 10000000);
	IMediaSeeking *seeking;
	HRESULT status = open_seeking(self, &seeking);
	if (FAILED(status))
		return status;
	status = stop ? IMediaSeeking_SetPositions(seeking, NULL, AM_SEEKING_NoPositioning, &time, AM_SEEKING_AbsolutePositioning) :
		IMediaSeeking_SetPositions(seeking, &time, AM_SEEKING_AbsolutePositioning, NULL, AM_SEEKING_NoPositioning);
	IMediaSeeking_Release(seeking);
	return status;
}

static HRESULT WINAPI position_put(IMediaPosition *self, REFTIME seconds) { return move(self, seconds, FALSE); }
static HRESULT WINAPI position_put_stop(IMediaPosition *self, REFTIME seconds) { return move(self, seconds, TRUE); }

static HRESULT WINAPI position_put_preroll(IMediaPosition *self, REFTIME seconds)
{
	(void)self, (void)seconds;
	return E_NOTIMPL;
}

static HRESULT WINAPI position_put_rate(IMediaPosition *self, double rate)
{
	IMediaSeeking *seeking;
	HRESULT status = open_seeking(self, &seeking);
	if (FAILED(status))
		return status;
	status = IMediaSeeking_SetRate(seeking, rate);
	IMediaSeeking_Release(seeking);
	return status;
}

static HRESULT WINAPI position_rate(IMediaPosition *self, double *out)
{
	IMediaSeeking *seeking;
	HRESULT status = open_seeking(self, &seeking);
	if (FAILED(status))
		return status;
	status = IMediaSeeking_GetRate(seeking, out);
	IMediaSeeking_Release(seeking);
	return status;
}

static HRESULT can(IMediaPosition *self, DWORD wanted, LONG *out)
{
	IMediaSeeking *seeking;
	DWORD able;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (FAILED(status = open_seeking(self, &seeking)))
		return status;
	if (SUCCEEDED(status = IMediaSeeking_GetCapabilities(seeking, &able)))
		*out = able & wanted ? OATRUE : OAFALSE;
	IMediaSeeking_Release(seeking);
	return status;
}

static HRESULT WINAPI position_forward(IMediaPosition *self, LONG *out) { return can(self, AM_SEEKING_CanSeekForwards, out); }
static HRESULT WINAPI position_backward(IMediaPosition *self, LONG *out) { return can(self, AM_SEEKING_CanSeekBackwards, out); }

static IMediaPositionVtbl position_table = {position_query, position_reference, position_release, position_type_count, position_type, position_names,
	position_invoke, position_duration, position_put, position_get, position_stop, position_put_stop, position_preroll, position_put_preroll,
	position_put_rate, position_rate, position_forward, position_backward};

void make_seconds(seconds *self, IUnknown *outer)
{
	self->position.lpVtbl = &position_table;
	self->outer = outer;
}
