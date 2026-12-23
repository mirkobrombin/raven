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
