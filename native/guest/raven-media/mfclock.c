/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the system's time as the source of a presentation clock. */
#include "mfplat.h"

/* What mfidl.h does not have: a clock started at this time goes on from where it is, and the properties of the system's time. */
#ifndef PRESENTATION_CURRENT_POSITION
#define PRESENTATION_CURRENT_POSITION 0x7fffffffffffffffll
#endif
#ifndef MFCLOCK_FREQUENCY_HNS
#define MFCLOCK_FREQUENCY_HNS 10000000
#define MFCLOCK_TOLERANCE_UNKNOWN 50000
#define MFCLOCK_JITTER_ISR 1000
#endif

typedef struct {
	IMFPresentationTimeSource face;
	IMFClockStateSink sink;
	LONG references;
	CRITICAL_SECTION lock;
	MFCLOCK_STATE state;
	/* The clock's time at a moment of the system's, from which it goes on at the rate. */
	LONGLONG offset;
	MFTIME moment;
	float rate;
} time_source;

static time_source *of_sink(IMFClockStateSink *sink) { return CONTAINING_RECORD(sink, time_source, sink); }

static HRESULT WINAPI source_query(IMFPresentationTimeSource *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFClock) || guid_equal(iid, &IID_IMFPresentationTimeSource))
		*out = self;
	else if (guid_equal(iid, &IID_IMFClockStateSink))
		*out = &((time_source *)self)->sink;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	IMFPresentationTimeSource_AddRef(self);
	return S_OK;
}

static ULONG WINAPI source_reference(IMFPresentationTimeSource *self) { return (ULONG)InterlockedIncrement(&((time_source *)self)->references); }

static ULONG WINAPI source_release(IMFPresentationTimeSource *self)
{
	time_source *const source = (time_source *)self;
	const LONG left = InterlockedDecrement(&source->references);
	if (!left) {
		DeleteCriticalSection(&source->lock);
		LocalFree(source);
	}
	return (ULONG)left;
}

static LONGLONG time_at(const time_source *source, MFTIME moment)
{
	return source->state == MFCLOCK_STATE_RUNNING ? source->offset + (LONGLONG)((double)(moment - source->moment) * source->rate) : source->offset;
}

static HRESULT WINAPI source_characteristics(IMFPresentationTimeSource *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ | MFCLOCK_CHARACTERISTICS_FLAG_IS_SYSTEM_CLOCK;
	return S_OK;
}

static HRESULT WINAPI source_correlated(IMFPresentationTimeSource *self, DWORD reserved, LONGLONG *time, MFTIME *moment)
{
	time_source *const source = (time_source *)self;
	if (!time || !moment)
		return E_POINTER;
	EnterCriticalSection(&source->lock);
	*moment = MFGetSystemTime();
	*time = time_at(source, *moment);
	LeaveCriticalSection(&source->lock);
	return S_OK;
}

static HRESULT WINAPI source_continuity(IMFPresentationTimeSource *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	return S_OK;
}

static HRESULT WINAPI source_state(IMFPresentationTimeSource *self, DWORD reserved, MFCLOCK_STATE *out)
{
	time_source *const source = (time_source *)self;
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&source->lock);
	*out = source->state;
	LeaveCriticalSection(&source->lock);
	return S_OK;
}

static HRESULT WINAPI source_properties(IMFPresentationTimeSource *self, MFCLOCK_PROPERTIES *out)
{
	if (!out)
		return E_POINTER;
	memset(out, 0, sizeof *out);
	out->qwClockFrequency = MFCLOCK_FREQUENCY_HNS;
	out->dwClockTolerance = MFCLOCK_TOLERANCE_UNKNOWN;
	out->dwClockJitter = MFCLOCK_JITTER_ISR;
	return S_OK;
}

static HRESULT WINAPI source_underlying(IMFPresentationTimeSource *self, IMFClock **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return MF_E_NO_CLOCK;
}

static IMFPresentationTimeSourceVtbl source_table = {
	source_query, source_reference, source_release, source_characteristics, source_correlated, source_continuity, source_state, source_properties, source_underlying
};

static HRESULT WINAPI sink_query(IMFClockStateSink *self, REFIID iid, void **out) { return source_query(&of_sink(self)->face, iid, out); }
static ULONG WINAPI sink_reference(IMFClockStateSink *self) { return source_reference(&of_sink(self)->face); }
static ULONG WINAPI sink_release(IMFClockStateSink *self) { return source_release(&of_sink(self)->face); }

static HRESULT WINAPI sink_start(IMFClockStateSink *self, MFTIME moment, LONGLONG offset)
{
	time_source *const source = of_sink(self);
	EnterCriticalSection(&source->lock);
	source->offset = offset == PRESENTATION_CURRENT_POSITION ? time_at(source, moment) : offset;
	source->moment = moment;
	source->state = MFCLOCK_STATE_RUNNING;
	LeaveCriticalSection(&source->lock);
	return S_OK;
}

static HRESULT WINAPI sink_stop(IMFClockStateSink *self, MFTIME moment)
{
	time_source *const source = of_sink(self);
	EnterCriticalSection(&source->lock);
	source->offset = 0;
	source->state = MFCLOCK_STATE_STOPPED;
	LeaveCriticalSection(&source->lock);
	return S_OK;
}

/* Goes from one of the two states to the other, at the time the clock shows. */
static HRESULT turn(time_source *source, MFCLOCK_STATE from, MFCLOCK_STATE to, MFTIME moment)
{
	HRESULT status = MF_E_INVALIDREQUEST;
	EnterCriticalSection(&source->lock);
	if (source->state == from) {
		source->offset = time_at(source, moment);
		source->moment = moment;
		source->state = to;
		status = S_OK;
	}
	LeaveCriticalSection(&source->lock);
	return status;
}

static HRESULT WINAPI sink_pause(IMFClockStateSink *self, MFTIME moment) { return turn(of_sink(self), MFCLOCK_STATE_RUNNING, MFCLOCK_STATE_PAUSED, moment); }
static HRESULT WINAPI sink_restart(IMFClockStateSink *self, MFTIME moment) { return turn(of_sink(self), MFCLOCK_STATE_PAUSED, MFCLOCK_STATE_RUNNING, moment); }

static HRESULT WINAPI sink_rate(IMFClockStateSink *self, MFTIME moment, float rate)
{
	time_source *const source = of_sink(self);
	EnterCriticalSection(&source->lock);
	source->offset = time_at(source, moment);
	source->moment = moment;
	source->rate = rate;
	LeaveCriticalSection(&source->lock);
	return S_OK;
}

static IMFClockStateSinkVtbl sink_table = {sink_query, sink_reference, sink_release, sink_start, sink_stop, sink_pause, sink_restart, sink_rate};

__declspec(dllexport) HRESULT WINAPI MFCreateSystemTimeSource(IMFPresentationTimeSource **out)
{
	time_source *source;
	if (!out)
		return E_POINTER;
	if (!(source = LocalAlloc(LPTR, sizeof *source)))
		return E_OUTOFMEMORY;
	source->face.lpVtbl = &source_table;
	source->sink.lpVtbl = &sink_table;
	source->references = 1;
	source->rate = 1;
	InitializeCriticalSection(&source->lock);
	*out = &source->face;
	return S_OK;
}
