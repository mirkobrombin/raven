/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the sample grabber, a sink that hands each sample to the program's callback. */
#include "paced.h"
#include "sink.h"

typedef struct {
	single_sink *sink;
	paced *queue;
	IMFSampleGrabberSinkCallback *callback;
	IMFMediaType *wanted;
	GUID major;
} grabber;

/* ---- the samples ---- */

static void show(void *owner, IMFSample *sample)
{
	grabber *const self = owner;
	IMFMediaBuffer *buffer;
	LONGLONG time = MAXLONGLONG, duration = MAXLONGLONG;
	DWORD flags = 0, length;
	BYTE *bytes;
	IMFSample_GetSampleTime(sample, &time);
	IMFSample_GetSampleDuration(sample, &duration);
	IMFSample_GetSampleFlags(sample, &flags);
	if (FAILED(IMFSample_ConvertToContiguousBuffer(sample, &buffer)))
		return;
	if (SUCCEEDED(IMFMediaBuffer_Lock(buffer, &bytes, NULL, &length))) {
		IMFSampleGrabberSinkCallback_OnProcessSample(self->callback, &self->major, flags, time, duration, bytes, length);
		IMFMediaBuffer_Unlock(buffer);
	}
	IMFMediaBuffer_Release(buffer);
}

/* ---- what the sink does ---- */

static HRESULT major(void *owner, GUID *out)
{
	*out = ((grabber *)owner)->major;
	return S_OK;
}

static HRESULT type_at(void *owner, DWORD index, IMFMediaType **out)
{
	*out = ((grabber *)owner)->wanted;
	IMFMediaType_AddRef(*out);
	return S_OK;
}

/* Everything the program asked for must be there; what it left open may be anything. */
static HRESULT supports(void *owner, IMFMediaType *type)
{
	WINBOOL matches;
	const HRESULT status = IMFMediaType_Compare(((grabber *)owner)->wanted, (IMFAttributes *)type, MF_ATTRIBUTES_MATCH_OUR_ITEMS, &matches);
	return FAILED(status) ? status : matches ? S_OK : MF_E_INVALIDMEDIATYPE;
}

static HRESULT add(void *owner, IMFSample *sample) { return add_paced(((grabber *)owner)->queue, sample); }
static HRESULT mark(void *owner, BOOL ends, const PROPVARIANT *context) { return mark_paced(((grabber *)owner)->queue, ends, context); }
static HRESULT flush(void *owner) { return flush_paced(((grabber *)owner)->queue); }
static HRESULT preroll(void *owner) { return S_OK; }

static void set_clock(void *owner, IMFPresentationClock *clock)
{
	grabber *const self = owner;
	set_paced_clock(self->queue, clock);
	IMFSampleGrabberSinkCallback_OnSetPresentationClock(self->callback, clock);
}

static HRESULT start(void *owner, MFTIME moment, LONGLONG offset)
{
	grabber *const self = owner;
	IMFSampleGrabberSinkCallback_OnClockStart(self->callback, moment, offset);
	return start_paced(self->queue, offset);
}

static HRESULT stop(void *owner, MFTIME moment)
{
	grabber *const self = owner;
	IMFSampleGrabberSinkCallback_OnClockStop(self->callback, moment);
	return stop_paced(self->queue);
}

static HRESULT pause_grabbing(void *owner, MFTIME moment)
{
	grabber *const self = owner;
	IMFSampleGrabberSinkCallback_OnClockPause(self->callback, moment);
	return pause_paced(self->queue);
}
