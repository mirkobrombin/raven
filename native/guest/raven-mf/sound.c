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
