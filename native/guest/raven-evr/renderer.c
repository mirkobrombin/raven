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
