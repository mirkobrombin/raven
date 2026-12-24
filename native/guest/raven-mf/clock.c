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

static HRESULT tell(IMFClockStateSink *sink, const change *change)
{
	switch (change->kind) {
	case STARTS: return IMFClockStateSink_OnClockStart(sink, change->moment, change->offset);
	case STOPS: return IMFClockStateSink_OnClockStop(sink, change->moment);
	case PAUSES: return IMFClockStateSink_OnClockPause(sink, change->moment);
	case RESTARTS: return IMFClockStateSink_OnClockRestart(sink, change->moment);
	default: return IMFClockStateSink_OnClockSetRate(sink, change->moment, change->rate);
	}
}

static void tell_sinks(presentation_clock *clock)
{
	EnterCriticalSection(&clock->lock);
	while (clock->first) {
		notice *const item = clock->first;
		if (!(clock->first = item->next))
			clock->last = NULL;
		LeaveCriticalSection(&clock->lock);
		tell(item->sink, &item->change);
		IMFClockStateSink_Release(item->sink);
		LocalFree(item);
		EnterCriticalSection(&clock->lock);
	}
	clock->telling = FALSE;
	LeaveCriticalSection(&clock->lock);
}

/* The time source hears of a change first and directly; when it is one of the sinks too, once is enough. */
static void announce(presentation_clock *clock, IMFClockStateSink *sink, change change)
{
	notice *const item = sink == clock->source_sink ? NULL : LocalAlloc(LPTR, sizeof *item);
	if (!item)
		return;
	item->sink = sink;
	IMFClockStateSink_AddRef(sink);
	item->change = change;
	if (clock->last)
		clock->last->next = item;
	else
		clock->first = item;
	clock->last = item;
	if (!clock->telling)
		clock->telling = SUCCEEDED(MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &clock->teller.face, NULL));
}

/* ---- timers ---- */

static HRESULT WINAPI key_query(IUnknown *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(iid, &IID_IUnknown))
		return E_NOINTERFACE;
	*out = self;
	IUnknown_AddRef(self);
	return S_OK;
}

static ULONG WINAPI key_reference(IUnknown *self) { return (ULONG)InterlockedIncrement(&((clock_timer *)self)->references); }

static ULONG WINAPI key_release(IUnknown *self)
{
	const LONG left = InterlockedDecrement(&((clock_timer *)self)->references);
	if (!left)
		LocalFree(self);
	return (ULONG)left;
}

static IUnknownVtbl key_table = {key_query, key_reference, key_release};

static void end_timer(clock_timer *timer, BOOL calls, HRESULT status)
{
	if (calls) {
		IMFAsyncResult_SetStatus(timer->result, status);
		MFInvokeCallback(timer->result);
	}
	IMFAsyncResult_Release(timer->result);
	IUnknown_Release(&timer->key);
}

static BOOL shown_time(presentation_clock *clock, LONGLONG *time)
{
	MFTIME moment;
	return clock->source && SUCCEEDED(IMFPresentationTimeSource_GetCorrelatedTime(clock->source, 0, time, &moment));
}

/* Waits for the timer that comes first at the rate of now. */
static void wait_for_timer(presentation_clock *clock)
{
	double least = -1;
	LONGLONG now;
	const clock_timer *timer;
	if (clock->waits)
		MFCancelWorkItem(clock->waiting);
	clock->waits = FALSE;
	if (clock->state != MFCLOCK_STATE_RUNNING || !clock->timers || !shown_time(clock, &now))
		return;
	for (timer = clock->timers; timer; timer = timer->next) {
		const double left = (double)(timer->time - now) / clock->rate / 10000;
		if (least < 0 || left < least)
			least = left > 0 ? left : 0;
	}
	clock->waits = SUCCEEDED(MFScheduleWorkItem(&clock->waker.face, NULL, least < MAXLONG ? -(INT64)least - 1 : -(INT64)MAXLONG, &clock->waiting));
}

static void ring_timers(presentation_clock *clock)
{
	clock_timer *due = NULL, **at = &clock->timers;
	LONGLONG now;
	EnterCriticalSection(&clock->lock);
	clock->waits = FALSE;
	if (clock->state == MFCLOCK_STATE_RUNNING && shown_time(clock, &now)) {
		while (*at) {
			clock_timer *const timer = *at;
			if (clock->rate < 0 ? timer->time < now : timer->time > now) {
				at = &timer->next;
				continue;
			}
			*at = timer->next;
			timer->next = due;
			due = timer;
		}
		wait_for_timer(clock);
	}
	LeaveCriticalSection(&clock->lock);
	while (due) {
		clock_timer *const timer = due;
		due = timer->next;
		end_timer(timer, TRUE, S_OK);
	}
}

/* Ends the timers of a clock that stopped. */
static void end_timers(clock_timer *timers, BOOL calls)
{
	while (timers) {
		clock_timer *const timer = timers;
		timers = timer->next;
		end_timer(timer, calls, MF_S_CLOCK_STOPPED);
	}
}

/* ---- the clock ---- */

static HRESULT WINAPI clock_query(IMFPresentationClock *self, REFIID iid, void **out)
{
	presentation_clock *const clock = (presentation_clock *)self;
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IMFClock) || same(iid, &IID_IMFPresentationClock))
		*out = self;
	else if (same(iid, &IID_IMFRateControl))
		*out = &clock->control;
	else if (same(iid, &IID_IMFTimer))
		*out = &clock->timer;
	else if (same(iid, &IID_IMFShutdown))
		*out = &clock->shutdown;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	IMFPresentationClock_AddRef(self);
	return S_OK;
}

static ULONG WINAPI clock_reference(IMFPresentationClock *self) { return (ULONG)InterlockedIncrement(&((presentation_clock *)self)->references); }

static void drop_source(presentation_clock *clock)
{
	if (clock->source)
		IMFPresentationTimeSource_Release(clock->source);
	if (clock->source_sink)
		IMFClockStateSink_Release(clock->source_sink);
	clock->source = NULL;
	clock->source_sink = NULL;
}

static ULONG WINAPI clock_release(IMFPresentationClock *self)
{
	presentation_clock *const clock = (presentation_clock *)self;
	const LONG left = InterlockedDecrement(&clock->references);
	if (left)
		return (ULONG)left;
	/* No work item runs or waits: each holds the clock. */
	end_timers(clock->timers, FALSE);
	while (clock->first) {
		notice *const item = clock->first;
		clock->first = item->next;
		IMFClockStateSink_Release(item->sink);
		LocalFree(item);
	}
	while (clock->sinks) {
		sink_entry *const entry = clock->sinks;
		clock->sinks = entry->next;
		IMFClockStateSink_Release(entry->sink);
		LocalFree(entry);
	}
	drop_source(clock);
	DeleteCriticalSection(&clock->lock);
	LocalFree(clock);
	return 0;
}

/* Asks the source, which the clock shows, with the lock held. */
#define ASK_SOURCE(name, parameters, argument, call) \
static HRESULT WINAPI clock_##name parameters \
{ \
	presentation_clock *const clock = (presentation_clock *)self; \
	HRESULT status; \
	if (!(argument)) \
		return E_POINTER; \
	EnterCriticalSection(&clock->lock); \
	status = clock->source ? call : MF_E_CLOCK_NO_TIME_SOURCE; \
	LeaveCriticalSection(&clock->lock); \
	return status; \
}
ASK_SOURCE(characteristics, (IMFPresentationClock *self, DWORD *out), out, IMFPresentationTimeSource_GetClockCharacteristics(clock->source, out))
ASK_SOURCE(correlated, (IMFPresentationClock *self, DWORD reserved, LONGLONG *time, MFTIME *moment), time && moment,
	IMFPresentationTimeSource_GetCorrelatedTime(clock->source, reserved, time, moment))
ASK_SOURCE(properties, (IMFPresentationClock *self, MFCLOCK_PROPERTIES *out), out, IMFPresentationTimeSource_GetProperties(clock->source, out))

static HRESULT WINAPI clock_continuity(IMFPresentationClock *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	return S_OK;
}

static HRESULT WINAPI clock_state(IMFPresentationClock *self, DWORD reserved, MFCLOCK_STATE *out)
{
	presentation_clock *const clock = (presentation_clock *)self;
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&clock->lock);
	*out = MFCLOCK_STATE_INVALID;
	if (clock->source)
		status = IMFPresentationTimeSource_GetState(clock->source, reserved, out);
	LeaveCriticalSection(&clock->lock);
	return status;
}

static HRESULT WINAPI clock_get_time(IMFPresentationClock *self, MFTIME *out)
{
	MFTIME moment;
	return out ? clock_correlated(self, 0, out, &moment) : E_POINTER;
}

static HRESULT WINAPI clock_set_source(IMFPresentationClock *self, IMFPresentationTimeSource *source)
{
	presentation_clock *const clock = (presentation_clock *)self;
	IMFClockStateSink *sink = NULL;
	HRESULT status = source ? IMFPresentationTimeSource_QueryInterface(source, &IID_IMFClockStateSink, (void **)&sink) : S_OK;
	if (FAILED(status))
		return status;
	EnterCriticalSection(&clock->lock);
	if (clock->closed) {
		LeaveCriticalSection(&clock->lock);
		if (sink)
			IMFClockStateSink_Release(sink);
		return MF_E_SHUTDOWN;
	}
	drop_source(clock);
	clock->source_sink = sink;
	if ((clock->source = source))
		IMFPresentationTimeSource_AddRef(source);
	if (sink && clock->state == MFCLOCK_STATE_RUNNING)
		status = IMFClockStateSink_OnClockStart(sink, MFGetSystemTime(), clock->offset);
	wait_for_timer(clock);
	LeaveCriticalSection(&clock->lock);
	return status;
}

static HRESULT WINAPI clock_get_source(IMFPresentationClock *self, IMFPresentationTimeSource **out)
{
	presentation_clock *const clock = (presentation_clock *)self;
	HRESULT status = MF_E_CLOCK_NO_TIME_SOURCE;
	if (!out)
		return E_INVALIDARG;
	EnterCriticalSection(&clock->lock);
	if ((*out = clock->source)) {
		IMFPresentationTimeSource_AddRef(*out);
		status = S_OK;
	}
	LeaveCriticalSection(&clock->lock);
	return status;
}

static HRESULT WINAPI clock_add_sink(IMFPresentationClock *self, IMFClockStateSink *sink)
{
	presentation_clock *const clock = (presentation_clock *)self;
	sink_entry **at, *entry;
	HRESULT status = S_OK;
	if (!sink)
		return E_INVALIDARG;
	EnterCriticalSection(&clock->lock);
	for (at = &clock->sinks; *at && (*at)->sink != sink; at = &(*at)->next)
		;
	if (clock->closed)
		status = MF_E_SHUTDOWN;
	else if (*at)
		status = E_INVALIDARG;
	else if (!(entry = LocalAlloc(LPTR, sizeof *entry)))
		status = E_OUTOFMEMORY;
	else {
		entry->sink = sink;
		IMFClockStateSink_AddRef(sink);
		*at = entry;
		/* One that joins a clock on its way learns of that. */
		if (clock->state == MFCLOCK_STATE_RUNNING || clock->state == MFCLOCK_STATE_PAUSED)
			announce(clock, sink, (change){STARTS, MFGetSystemTime(), clock->offset, clock->rate});
		if (clock->state == MFCLOCK_STATE_PAUSED)
			announce(clock, sink, (change){PAUSES, MFGetSystemTime(), 0, clock->rate});
	}
	LeaveCriticalSection(&clock->lock);
	return status;
}

static HRESULT WINAPI clock_remove_sink(IMFPresentationClock *self, IMFClockStateSink *sink)
{
	presentation_clock *const clock = (presentation_clock *)self;
	sink_entry **at, *entry;
	HRESULT status;
	if (!sink)
		return E_INVALIDARG;
	EnterCriticalSection(&clock->lock);
	for (at = &clock->sinks; *at && (*at)->sink != sink; at = &(*at)->next)
		;
	status = clock->closed ? MF_E_SHUTDOWN : S_OK;
	if ((entry = SUCCEEDED(status) ? *at : NULL))
		*at = entry->next;
	LeaveCriticalSection(&clock->lock);
	if (entry) {
		IMFClockStateSink_Release(entry->sink);
		LocalFree(entry);
	}
	return status;
}

/* Has the source make the change, and then tells the sinks. */
static HRESULT make_change(presentation_clock *clock, change change, MFCLOCK_STATE next)
{
	const sink_entry *entry;
	HRESULT status;
	if (clock->closed)
		return MF_E_SHUTDOWN;
	if (!clock->source)
		return MF_E_CLOCK_NO_TIME_SOURCE;
	change.moment = MFGetSystemTime();
	if (FAILED(status = tell(clock->source_sink, &change)))
		return status;
	clock->state = next;
	for (entry = clock->sinks; entry; entry = entry->next)
		announce(clock, entry->sink, change);
	wait_for_timer(clock);
	return S_OK;
}

static HRESULT WINAPI clock_start(IMFPresentationClock *self, LONGLONG offset)
{
	presentation_clock *const clock = (presentation_clock *)self;
	HRESULT status;
	EnterCriticalSection(&clock->lock);
	status = make_change(clock, (change){offset == PRESENTATION_CURRENT_POSITION && clock->state == MFCLOCK_STATE_PAUSED ? RESTARTS : STARTS, 0, offset, clock->rate},
		MFCLOCK_STATE_RUNNING);
	if (SUCCEEDED(status))
		clock->offset = offset;
	LeaveCriticalSection(&clock->lock);
	return status;
}

static HRESULT WINAPI clock_stop(IMFPresentationClock *self)
{
	presentation_clock *const clock = (presentation_clock *)self;
	clock_timer *timers = NULL;
	HRESULT status;
	EnterCriticalSection(&clock->lock);
	if (clock->state == MFCLOCK_STATE_STOPPED && !clock->closed)
		status = MF_E_CLOCK_STATE_ALREADY_SET;
	else if (SUCCEEDED(status = make_change(clock, (change){STOPS, 0, 0, clock->rate}, MFCLOCK_STATE_STOPPED))) {
		timers = clock->timers;
		clock->timers = NULL;
	}
	LeaveCriticalSection(&clock->lock);
	end_timers(timers, TRUE);
	return status;
}

static HRESULT WINAPI clock_pause(IMFPresentationClock *self)
{
	presentation_clock *const clock = (presentation_clock *)self;
	HRESULT status;
	EnterCriticalSection(&clock->lock);
	if (clock->source && !clock->closed && clock->state != MFCLOCK_STATE_RUNNING)
		status = clock->state == MFCLOCK_STATE_PAUSED ? MF_E_CLOCK_STATE_ALREADY_SET : MF_E_INVALIDREQUEST;
	else
		status = make_change(clock, (change){PAUSES, 0, 0, clock->rate}, MFCLOCK_STATE_PAUSED);
	LeaveCriticalSection(&clock->lock);
	return status;
}

static IMFPresentationClockVtbl clock_table = {
	clock_query, clock_reference, clock_release, clock_characteristics, clock_correlated, clock_continuity, clock_state, clock_properties, clock_set_source,
	clock_get_source, clock_get_time, clock_add_sink, clock_remove_sink, clock_start, clock_stop, clock_pause
};

/* ---- rate, timers and shutdown ---- */

static HRESULT WINAPI control_query(IMFRateControl *self, REFIID iid, void **out) { return clock_query(&of_control(self)->face, iid, out); }
static ULONG WINAPI control_reference(IMFRateControl *self) { return clock_reference(&of_control(self)->face); }
static ULONG WINAPI control_release(IMFRateControl *self) { return clock_release(&of_control(self)->face); }

static HRESULT WINAPI control_set(IMFRateControl *self, WINBOOL thin, float rate)
{
	presentation_clock *const clock = of_control(self);
	HRESULT status;
	if (thin)
		return MF_E_THINNING_UNSUPPORTED;
	if (!rate)
		return MF_E_UNSUPPORTED_RATE;
	EnterCriticalSection(&clock->lock);
	{
		const float before = clock->rate;
		clock->rate = rate;
		if (FAILED(status = make_change(clock, (change){CHANGES_RATE, 0, 0, rate}, clock->state)))
			clock->rate = before;
	}
	LeaveCriticalSection(&clock->lock);
	return status;
}

static HRESULT WINAPI control_get(IMFRateControl *self, WINBOOL *thin, float *rate)
{
	presentation_clock *const clock = of_control(self);
	if (!rate)
		return E_INVALIDARG;
	if (thin)
		*thin = FALSE;
	EnterCriticalSection(&clock->lock);
	*rate = clock->rate;
	LeaveCriticalSection(&clock->lock);
	return S_OK;
}

static IMFRateControlVtbl control_table = {control_query, control_reference, control_release, control_set, control_get};

static HRESULT WINAPI timer_query(IMFTimer *self, REFIID iid, void **out) { return clock_query(&of_timer(self)->face, iid, out); }
static ULONG WINAPI timer_reference(IMFTimer *self) { return clock_reference(&of_timer(self)->face); }
static ULONG WINAPI timer_release(IMFTimer *self) { return clock_release(&of_timer(self)->face); }

static HRESULT WINAPI timer_set(IMFTimer *self, DWORD flags, LONGLONG time, IMFAsyncCallback *callback, IUnknown *state, IUnknown **key)
{
	presentation_clock *const clock = of_timer(self);
	clock_timer *timer;
	LONGLONG now = 0;
	HRESULT status;
	if (!callback)
		return E_INVALIDARG;
	if (!(timer = LocalAlloc(LPTR, sizeof *timer)))
		return E_OUTOFMEMORY;
	timer->key.lpVtbl = &key_table;
	timer->references = 1;
	if (FAILED(status = MFCreateAsyncResult(NULL, callback, state, &timer->result))) {
		LocalFree(timer);
		return status;
	}
	EnterCriticalSection(&clock->lock);
	if (clock->closed || !clock->source) {
		status = clock->closed ? MF_E_SHUTDOWN : MF_E_CLOCK_NO_TIME_SOURCE;
	} else if (clock->state == MFCLOCK_STATE_STOPPED) {
		status = MF_S_CLOCK_STOPPED;
	} else {
		if (flags & MFTIMER_RELATIVE)
			shown_time(clock, &now);
		timer->time = now + time;
		timer->next = clock->timers;
		clock->timers = timer;
		if (key) {
			*key = &timer->key;
			IUnknown_AddRef(*key);
		}
		wait_for_timer(clock);
	}
	LeaveCriticalSection(&clock->lock);
	if (status != S_OK)
		end_timer(timer, FALSE, S_OK);
	return status;
}

static HRESULT WINAPI timer_cancel(IMFTimer *self, IUnknown *key)
{
	presentation_clock *const clock = of_timer(self);
	clock_timer **at, *timer;
	EnterCriticalSection(&clock->lock);
	for (at = &clock->timers; *at && &(*at)->key != key; at = &(*at)->next)
		;
	if ((timer = *at)) {
		*at = timer->next;
		wait_for_timer(clock);
	}
	LeaveCriticalSection(&clock->lock);
	if (timer)
		end_timer(timer, FALSE, S_OK);
	return S_OK;
}

static IMFTimerVtbl timer_table = {timer_query, timer_reference, timer_release, timer_set, timer_cancel};

static HRESULT WINAPI shutdown_query(IMFShutdown *self, REFIID iid, void **out) { return clock_query(&of_shutdown(self)->face, iid, out); }
static ULONG WINAPI shutdown_reference(IMFShutdown *self) { return clock_reference(&of_shutdown(self)->face); }
static ULONG WINAPI shutdown_release(IMFShutdown *self) { return clock_release(&of_shutdown(self)->face); }

static HRESULT WINAPI shutdown_close(IMFShutdown *self)
{
	presentation_clock *const clock = of_shutdown(self);
	clock_timer *timers;
	EnterCriticalSection(&clock->lock);
	clock->closed = TRUE;
	timers = clock->timers;
	clock->timers = NULL;
	wait_for_timer(clock);
	LeaveCriticalSection(&clock->lock);
	end_timers(timers, FALSE);
	return S_OK;
}

static HRESULT WINAPI shutdown_status(IMFShutdown *self, MFSHUTDOWN_STATUS *out)
{
	presentation_clock *const clock = of_shutdown(self);
	HRESULT status;
	if (!out)
		return E_INVALIDARG;
	EnterCriticalSection(&clock->lock);
	status = clock->closed ? S_OK : MF_E_INVALIDREQUEST;
	LeaveCriticalSection(&clock->lock);
	if (SUCCEEDED(status))
		*out = MFSHUTDOWN_COMPLETED;
	return status;
}

static IMFShutdownVtbl shutdown_table = {shutdown_query, shutdown_reference, shutdown_release, shutdown_close, shutdown_status};

EXPORT HRESULT WINAPI MFCreatePresentationClock(IMFPresentationClock **out)
{
	presentation_clock *clock;
	if (!out)
		return E_POINTER;
	if (!(clock = LocalAlloc(LPTR, sizeof *clock)))
		return E_OUTOFMEMORY;
	clock->face.lpVtbl = &clock_table;
	clock->control.lpVtbl = &control_table;
	clock->timer.lpVtbl = &timer_table;
	clock->shutdown.lpVtbl = &shutdown_table;
	clock->teller = (work){{&work_table}, clock, tell_sinks};
	clock->waker = (work){{&work_table}, clock, ring_timers};
	clock->references = 1;
	clock->rate = 1;
	InitializeCriticalSection(&clock->lock);
	*out = &clock->face;
	return S_OK;
}
