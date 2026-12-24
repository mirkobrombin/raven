/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: plays samples on an audio endpoint. Every frame written has its place on the time line, so where the endpoint is
 * tells the time: gaps between samples are filled with silence, and what is late is left out. */
#include "sound.h"

/* What the endpoint holds, in 100 ns. A change of volume is heard only after that. */
enum { HELD = 2000000 };
/* How many samples are asked for at once. */
enum { ASKED = 3 };

/* A sample that waits for its turn, or a marker. */
typedef struct item {
	struct item *next;
	IMFMediaBuffer *buffer;
	BYTE *bytes;
	UINT32 frames, used;
	LONGLONG time;
	BOOL timed;
	/* A marker is reported when everything written before it has been heard. */
	BOOL marker, ends;
	PROPVARIANT context;
	UINT64 place;
} item;

typedef struct {
	item *first, *last;
} queue;

struct sound {
	CRITICAL_SECTION lock;
	IMFMediaEventQueue *events;
	IMMDevice *device;
	GUID session;
	ISimpleAudioVolume *volume;
	IAudioClient *client;
	IAudioRenderClient *render;
	IAudioClock *position;
	IMFPresentationClock *clock;
	/* Set by the endpoint when it has room, and by whoever adds something. */
	HANDLE news, thread;
	UINT32 rate, block, room;
	queue waiting, written_markers;
	/* The frames in `waiting`, and those handed to the endpoint since the last start. */
	UINT64 queued, written;
	/* The time of the first frame since the last start. */
	LONGLONG anchor;
	MFCLOCK_STATE state;
	UINT32 asked;
	/* A start or stop makes a new turn. */
	UINT32 turn;
	/* complete: the last thing added ends the segment. ended: that end was written, and silence keeps the time going after it. */
	BOOL prerolling, complete, ended, starved, failed;
	volatile LONG leaving;
};

/* ---- the queue ---- */

static void append(queue *to, item *added)
{
	added->next = NULL;
	if (to->last)
		to->last->next = added;
	else
		to->first = added;
	to->last = added;
}

static item *take(queue *from)
{
	item *const taken = from->first;
	if (taken && !(from->first = taken->next))
		from->last = NULL;
	return taken;
}

static void free_item(item *old)
{
	if (old->buffer) {
		IMFMediaBuffer_Unlock(old->buffer);
		IMFMediaBuffer_Release(old->buffer);
	}
	PropVariantClear(&old->context);
	LocalFree(old);
}

static void say(sound *self, MediaEventType type, HRESULT status, const PROPVARIANT *value)
{
	IMFMediaEventQueue_QueueEventParamVar(self->events, type, &GUID_NULL, status, value);
}

static void report(sound *self, item *marker, HRESULT status)
{
	say(self, MEStreamSinkMarker, status, &marker->context);
	free_item(marker);
}

static void drop_waiting(sound *self)
{
	item *old;
	while ((old = take(&self->waiting)))
		if (old->marker)
			report(self, old, E_ABORT);
		else
			free_item(old);
	self->queued = 0;
	self->complete = FALSE;
}

static void report_written(sound *self)
{
	item *old;
	while ((old = take(&self->written_markers)))
		report(self, old, S_OK);
}

/* ---- playing ---- */

static LONGLONG frames_in(const sound *self, LONGLONG time) { return time * self->rate / 10000000; }
static LONGLONG time_of(const sound *self, UINT64 frames) { return (LONGLONG)(frames * 10000000 / self->rate); }

static UINT64 heard(sound *self)
{
	UINT64 bytes = 0, frequency = 0;
	if (!self->position || FAILED(IAudioClock_GetPosition(self->position, &bytes, NULL)) || FAILED(IAudioClock_GetFrequency(self->position, &frequency)) ||
		!frequency)
		return 0;
	return frequency == self->rate ? bytes : bytes / (frequency / self->rate);
}

/* Silence when there are no bytes. */
static BOOL put(sound *self, const BYTE *bytes, UINT32 frames)
{
	BYTE *room;
	if (FAILED(IAudioRenderClient_GetBuffer(self->render, frames, &room)))
		return FALSE;
	if (bytes)
		memcpy(room, bytes, (SIZE_T)frames * self->block);
	if (FAILED(IAudioRenderClient_ReleaseBuffer(self->render, frames, bytes ? 0 : AUDCLNT_BUFFERFLAGS_SILENT)))
		return FALSE;
	self->written += frames;
	return TRUE;
}

/* Writes a part of the first sample, or the silence before it, or passes over what is late. */
static BOOL put_sample(sound *self, item *sample, UINT32 *room)
{
	const LONGLONG early = sample->timed ? frames_in(self, sample->time - self->anchor) + sample->used - (LONGLONG)self->written : 0;
	const LONGLONG ignored = self->rate / 100;
	const UINT32 left = sample->frames - sample->used;
	UINT32 count;
	self->ended = FALSE;
	if (early > ignored) {
		count = early < *room ? (UINT32)early : *room;
		*room -= count;
		return put(self, NULL, count);
	}
	if (early < -ignored) {
		count = -early < left ? (UINT32)-early : left;
	} else {
		count = left < *room ? left : *room;
		if (count && !put(self, sample->bytes + (SIZE_T)sample->used * self->block, count))
			return FALSE;
		*room -= count;
	}
	sample->used += count;
	self->queued -= count;
	if (sample->used == sample->frames)
		free_item(take(&self->waiting));
	return TRUE;
}
