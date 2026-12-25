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
