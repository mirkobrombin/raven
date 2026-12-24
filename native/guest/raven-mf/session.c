/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the media session, which plays topologies one after another. A thread of its own carries out what the program asks
 * for, one command at a time, and handles what sources and sinks say. */
#include "presentation.h"

typedef enum { SET, CLEAR, START, PAUSE, STOP, CLOSE, RATE } command_kind;

typedef struct command {
	struct command *next;
	command_kind kind;
	IMFTopology *topology;
	DWORD flags;
	PROPVARIANT position;
	float rate;
} command;

/* What the thread waits for. */
typedef enum { NOTHING, SOURCES_START, SINKS_PREROLL, SINKS_START, ALL_PAUSE, ALL_STOP, ALL_END } step;

typedef struct waiting {
	struct waiting *next;
	presentation *presentation;
} waiting;

typedef struct {
	IMFMediaSession face;
	IMFGetService services;
	IMFRateControl control;
	IMFRateSupport support;
	LONG references;
	/* For the commands, the closing and `current`, which only the thread changes. */
	CRITICAL_SECTION lock;
	command *first, *last;
	IMFMediaEventQueue *events;
	IMFPresentationClock *clock;
	mailbox *box;
	HANDLE thread;
	BOOL shut;
	/* The rest is the thread's. */
	presentation *current;
	waiting *next;
	MFCLOCK_STATE state;
	step step;
	LONGLONG offset;
	/* The command that is carried out, by the event that ends it; none for what the session does by itself. */
	MediaEventType answer;
} session;

/* ---- telling the program ---- */

static void say(session *self, MediaEventType type, HRESULT status) { IMFMediaEventQueue_QueueEventParamVar(self->events, type, &GUID_NULL, status, NULL); }

static void say_topology(session *self, MediaEventType type, HRESULT status, IMFTopology *topology, UINT32 state)
{
	IMFMediaEvent *event;
	PROPVARIANT value;
	value.vt = topology ? VT_UNKNOWN : VT_EMPTY;
	value.punkVal = (IUnknown *)topology;
	if (FAILED(MFCreateMediaEvent(type, &GUID_NULL, status, &value, &event)))
		return;
	if (type == MESessionTopologyStatus)
		IMFMediaEvent_SetUINT32(event, &MF_EVENT_TOPOLOGY_STATUS, state);
	IMFMediaEventQueue_QueueEvent(self->events, event);
	IMFMediaEvent_Release(event);
}

static void say_started(session *self, HRESULT status)
{
	IMFMediaEvent *event;
	if (FAILED(MFCreateMediaEvent(MESessionStarted, &GUID_NULL, status, NULL, &event)))
		return;
	IMFMediaEvent_SetUINT64(event, &MF_EVENT_PRESENTATION_TIME_OFFSET, 0);
	IMFMediaEventQueue_QueueEvent(self->events, event);
	IMFMediaEvent_Release(event);
}

/* Ends the command that is carried out. */
static void answer(session *self, HRESULT status)
{
	const MediaEventType type = self->answer;
	self->answer = MEUnknown;
	self->step = NOTHING;
	if (type == MESessionStarted)
		say_started(self, status);
	else if (type != MEUnknown)
		say(self, type, status);
	else if (FAILED(status))
		say(self, MEError, status);
}

/* ---- the current presentation ---- */

static BOOL is_output(const element *each) { return each->kind == MF_TOPOLOGY_OUTPUT_NODE; }
