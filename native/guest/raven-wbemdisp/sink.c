/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: the object scripts hear the answers of their calls from. What it has to tell waits in a queue: on a thread with
 * messages it is told when the thread next takes them, and on any other at once. */
#include "wbemdisp.h"
#include "../raven-dual/events.h"

enum { OBJECT_READY = 1, COMPLETED, PROGRESS, OBJECT_PUT };
enum { TELL = WM_APP, WATCH_TIMER = 1, WATCH_PERIOD = 100 };

typedef struct news news;
struct news {
	news *next;
	DISPID what;
	HRESULT status;
	IDispatch *object, *context;
};

typedef struct {
	IDispatch *events, *context;
	BOOL stopped;
} watching;

typedef struct {
	thing base;
	event_part events;
	/* Where a thread with messages is told; without one, calls are made at once and events are awaited on threads. */
	HWND window;
	CRITICAL_SECTION lock;
	news *first, *last;
	watching *watched[32];
} sink;

static const event_name sink_events_names[] = {{L"OnObjectReady", OBJECT_READY, 2}, {L"OnCompleted", COMPLETED, 3}, {L"OnProgress", PROGRESS, 4},
	{L"OnObjectPut", OBJECT_PUT, 2}};
static const event_kind sink_events_kind = {&DIID_ISWbemSinkEvents, sink_events_names, ARRAYSIZE(sink_events_names)};

static void set_object(VARIANT *value, IDispatch *object)
{
	V_VT(value) = VT_DISPATCH;
	V_DISPATCH(value) = object;
}

static void tell_one(sink *self, const news *one)
{
	VARIANT values[3];
	int count = 0;
	if (one->what == COMPLETED) {
		V_VT(&values[count]) = VT_I4;
		V_I4(&values[count++]) = one->status;
	}
	set_object(&values[count++], one->object);
	set_object(&values[count++], one->context);
	events_tell_all(&self->events, one->what, values, count);
}

/* Tells all that waits, one after the other also when a listener makes more of it. */
static void tell_waiting(sink *self)
{
	for (;;) {
		news *one;
		EnterCriticalSection(&self->lock);
		if ((one = self->first) && !(self->first = one->next))
			self->last = NULL;
		LeaveCriticalSection(&self->lock);
		if (!one)
			return;
		tell_one(self, one);
		if (one->object)
			IDispatch_Release(one->object);
		if (one->context)
			IDispatch_Release(one->context);
		release_memory(one);
		thing_Release(self);
	}
}
