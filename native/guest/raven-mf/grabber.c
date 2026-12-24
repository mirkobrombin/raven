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

static HRESULT restart(void *owner, MFTIME moment)
{
	grabber *const self = owner;
	IMFSampleGrabberSinkCallback_OnClockRestart(self->callback, moment);
	return restart_paced(self->queue);
}

static HRESULT set_rate(void *owner, MFTIME moment, float rate)
{
	return IMFSampleGrabberSinkCallback_OnClockSetRate(((grabber *)owner)->callback, moment, rate);
}

static void end(void *owner)
{
	grabber *const self = owner;
	end_paced(self->queue);
	IMFSampleGrabberSinkCallback_OnShutdown(self->callback);
}

static void free_grabber(void *owner)
{
	grabber *const self = owner;
	if (self->queue)
		free_paced(self->queue);
	IMFSampleGrabberSinkCallback_Release(self->callback);
	IMFMediaType_Release(self->wanted);
	LocalFree(self);
}

static const sink_operations operations = {
	.major = major, .type_count = 1, .type = type_at, .supports = supports, .set_type = supports, .add = add, .mark = mark, .flush = flush, .preroll = preroll,
	.set_clock = set_clock, .start = start, .stop = stop, .pause = pause_grabbing, .restart = restart, .rate = set_rate, .end = end, .free = free_grabber
};

/* ---- making one ---- */

/* The activation object carries the type and the callback in attributes of its own. */
DEFINE_GUID(RAVEN_GRABBER_TYPE, 0x6f0c5a10, 0x3d53, 0x4b8e, 0x9a, 0x61, 0x0d, 0x4e, 0x27, 0xb5, 0x91, 0x33);
DEFINE_GUID(RAVEN_GRABBER_CALLBACK, 0x6f0c5a11, 0x3d53, 0x4b8e, 0x9a, 0x61, 0x0d, 0x4e, 0x27, 0xb5, 0x91, 0x33);

static HRESULT make_grabber(IMFAttributes *attributes, IUnknown *with, IUnknown **out)
{
	grabber *const self = LocalAlloc(LPTR, sizeof *self);
	pace pace = {.show = show, .owner = self};
	UINT32 ignores = 0;
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	IMFAttributes_GetUINT32(attributes, &MF_SAMPLEGRABBERSINK_IGNORE_CLOCK, &ignores);
	pace.ignores_clock = ignores != 0;
	if (FAILED(status = IMFAttributes_GetUnknown(attributes, &RAVEN_GRABBER_TYPE, &IID_IMFMediaType, (void **)&self->wanted))) {
		LocalFree(self);
		return status;
	}
	if (FAILED(status = IMFAttributes_GetUnknown(attributes, &RAVEN_GRABBER_CALLBACK, &IID_IMFSampleGrabberSinkCallback, (void **)&self->callback))) {
		IMFMediaType_Release(self->wanted);
		LocalFree(self);
		return status;
	}
	if (FAILED(status = IMFMediaType_GetMajorType(self->wanted, &self->major)) ||
		FAILED(status = make_sink(&operations, MEDIASINK_FIXED_STREAMS | (ignores ? MEDIASINK_RATELESS : 0), &self->sink))) {
		free_grabber(self);
		return status;
	}
	if (FAILED(status = make_paced(&pace, events_of_sink(self->sink), &self->queue))) {
		release_sink(self->sink);
		free_grabber(self);
		return status;
	}
	own_sink(self->sink, self);
	*out = (IUnknown *)face_of_sink(self->sink);
	return S_OK;
}

static void shut_grabber(IUnknown *sink) { IMFMediaSink_Shutdown((IMFMediaSink *)sink); }

EXPORT HRESULT WINAPI MFCreateSampleGrabberSinkActivate(IMFMediaType *type, IMFSampleGrabberSinkCallback *callback, IMFActivate **out)
{
	static const maker grabbers = {make_grabber, shut_grabber};
	IMFAttributes *attributes;
	HRESULT status;
	if (!type || !callback || !out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = MFCreateAttributes(&attributes, 2)))
		return status;
	if (SUCCEEDED(status = IMFAttributes_SetUnknown(attributes, &RAVEN_GRABBER_TYPE, (IUnknown *)type)) &&
		SUCCEEDED(status = IMFAttributes_SetUnknown(attributes, &RAVEN_GRABBER_CALLBACK, (IUnknown *)callback)))
		status = make_activate(attributes, &grabbers, NULL, out);
	IMFAttributes_Release(attributes);
	return status;
}
