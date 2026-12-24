/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven evr component: the video mixer, a transform that turns the pictures of one stream into 32-bit colours at the size its output has. */
#include "evr.h"

typedef struct {
	IMFTransform transform;
	IMFVideoDeviceID device;
	IMFTopologyServiceLookupClient client;
	IMFGetService services;
	IMFVideoMixerControl control;
	LONG references;
	CRITICAL_SECTION lock;
	IMFAttributes *attributes, *stream_attributes;
	IMFMediaType *input, *output;
	/* How the pictures come, without their bytes. */
	picture shape;
	UINT32 width, height;
	/* The picture to draw next, and the one drawn last, which is drawn again on request. */
	IMFSample *waiting, *drawn;
	IMediaEventSink *events;
	MFVideoNormalizedRect place;
} mixer;

#define FACE(iface, member) FACE_OF(mixer, iface, member, query)

static const GUID *const inputs[] = {
	&MFVideoFormat_RGB32, &MFVideoFormat_ARGB32, &MFVideoFormat_NV12, &MFVideoFormat_YUY2, &MFVideoFormat_YV12, &MFVideoFormat_I420, &MFVideoFormat_IYUV,
	&MFVideoFormat_UYVY
};
static const GUID *const outputs[] = {&MFVideoFormat_RGB32, &MFVideoFormat_ARGB32};

static ULONG reference(mixer *self) { return (ULONG)InterlockedIncrement(&self->references); }

static void drop_sample(IMFSample **sample)
{
	if (*sample)
		IMFSample_Release(*sample);
	*sample = NULL;
}

static void drop_type(IMFMediaType **type)
{
	if (*type)
		IMFMediaType_Release(*type);
	*type = NULL;
}

static ULONG release(mixer *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	drop_sample(&self->waiting);
	drop_sample(&self->drawn);
	drop_type(&self->input);
	drop_type(&self->output);
	if (self->events)
		IMediaEventSink_Release(self->events);
	if (self->attributes)
		IMFAttributes_Release(self->attributes);
	if (self->stream_attributes)
		IMFAttributes_Release(self->stream_attributes);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

static HRESULT query(mixer *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFTransform) ? (void *)&self->transform :
		same(iid, &IID_IMFVideoDeviceID) ? (void *)&self->device :
		same(iid, &IID_IMFTopologyServiceLookupClient) ? (void *)&self->client :
		same(iid, &IID_IMFGetService) ? (void *)&self->services :
		same(iid, &IID_IMFVideoMixerControl) ? (void *)&self->control : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

static HRESULT leave(mixer *self, HRESULT status)
{
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- its streams ---- */

FACE(IMFTransform, transform)
