/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the presentation clock, which shows the time of its source and tells its sinks when it starts and stops. */
#include "mf.h"

typedef struct presentation_clock presentation_clock;

/* A function of the clock that a work queue calls. */
typedef struct {
	IMFAsyncCallback face;
	presentation_clock *clock;
	void (*action)(presentation_clock *);
} work;

typedef struct sink_entry {
	struct sink_entry *next;
	IMFClockStateSink *sink;
} sink_entry;

typedef enum { STARTS, STOPS, PAUSES, RESTARTS, CHANGES_RATE } change_kind;

typedef struct {
	change_kind kind;
	MFTIME moment;
	LONGLONG offset;
	float rate;
} change;

/* A change that a sink has yet to hear of. */
typedef struct notice {
	struct notice *next;
	IMFClockStateSink *sink;
	change change;
} notice;

/* A program's timer, whose own object is the key that cancels it. */
typedef struct clock_timer {
	IUnknown key;
	LONG references;
	struct clock_timer *next;
	LONGLONG time;
	IMFAsyncResult *result;
} clock_timer;

struct presentation_clock {
	IMFPresentationClock face;
	IMFRateControl control;
	IMFTimer timer;
	IMFShutdown shutdown;
	LONG references;
	CRITICAL_SECTION lock;
	IMFPresentationTimeSource *source;
	IMFClockStateSink *source_sink;
	sink_entry *sinks;
	notice *first, *last;
	clock_timer *timers;
	/* One work item tells the sinks, so they hear of the changes in order; one waits for the next timer. */
	work teller, waker;
	MFWORKITEM_KEY waiting;
	BOOL telling, waits, closed;
	MFCLOCK_STATE state;
	LONGLONG offset;
	float rate;
};

static presentation_clock *of_control(IMFRateControl *self) { return CONTAINING_RECORD(self, presentation_clock, control); }
static presentation_clock *of_timer(IMFTimer *self) { return CONTAINING_RECORD(self, presentation_clock, timer); }
static presentation_clock *of_shutdown(IMFShutdown *self) { return CONTAINING_RECORD(self, presentation_clock, shutdown); }

/* ---- the work items ---- */

static HRESULT WINAPI work_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IMFAsyncCallback))
		return E_NOINTERFACE;
	*out = self;
	IMFAsyncCallback_AddRef(self);
	return S_OK;
}

static ULONG WINAPI work_reference(IMFAsyncCallback *self) { return IMFPresentationClock_AddRef(&((work *)self)->clock->face); }
static ULONG WINAPI work_release(IMFAsyncCallback *self) { return IMFPresentationClock_Release(&((work *)self)->clock->face); }
static HRESULT WINAPI work_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI work_invoke(IMFAsyncCallback *self, IMFAsyncResult *result)
{
	((work *)self)->action(((work *)self)->clock);
	return S_OK;
}

static IMFAsyncCallbackVtbl work_table = {work_query, work_reference, work_release, work_parameters, work_invoke};

/* ---- telling the sinks ---- */
