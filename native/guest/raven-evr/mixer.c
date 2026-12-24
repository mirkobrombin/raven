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

static HRESULT WINAPI transform_limits(IMFTransform *self, DWORD *least_in, DWORD *most_in, DWORD *least_out, DWORD *most_out)
{
	if (!least_in || !most_in || !least_out || !most_out)
		return E_POINTER;
	*least_in = *most_in = *least_out = *most_out = 1;
	return S_OK;
}

static HRESULT WINAPI transform_count(IMFTransform *self, DWORD *in, DWORD *out)
{
	if (!in || !out)
		return E_POINTER;
	*in = *out = 1;
	return S_OK;
}

static HRESULT WINAPI transform_ids(IMFTransform *self, DWORD in_size, DWORD *in, DWORD out_size, DWORD *out)
{
	if (!in || !out)
		return E_POINTER;
	if (!in_size || !out_size)
		return MF_E_BUFFERTOOSMALL;
	*in = *out = 0;
	return S_OK;
}

static HRESULT WINAPI transform_input_info(IMFTransform *self, DWORD id, MFT_INPUT_STREAM_INFO *out)
{
	if (id || !out)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	memset(out, 0, sizeof *out);
	out->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
	return S_OK;
}

static HRESULT WINAPI transform_output_info(IMFTransform *face, DWORD id, MFT_OUTPUT_STREAM_INFO *out)
{
	mixer *const self = of_transform(face);
	if (id || !out)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	memset(out, 0, sizeof *out);
	out->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER | MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
	EnterCriticalSection(&self->lock);
	out->cbSize = self->width * self->height * 4;
	return leave(self, S_OK);
}

static HRESULT give_attributes(IMFAttributes *attributes, IMFAttributes **out)
{
	if (!out)
		return E_POINTER;
	*out = attributes;
	IMFAttributes_AddRef(attributes);
	return S_OK;
}

static HRESULT WINAPI transform_attributes(IMFTransform *self, IMFAttributes **out) { return give_attributes(of_transform(self)->attributes, out); }

static HRESULT WINAPI transform_input_attributes(IMFTransform *self, DWORD id, IMFAttributes **out)
{
	return id ? MF_E_INVALIDSTREAMNUMBER : give_attributes(of_transform(self)->stream_attributes, out);
}

static HRESULT WINAPI transform_output_attributes(IMFTransform *self, DWORD id, IMFAttributes **out) { return E_NOTIMPL; }
static HRESULT WINAPI transform_delete(IMFTransform *self, DWORD id) { return id ? MF_E_INVALIDSTREAMNUMBER : MF_E_INVALIDREQUEST; }
static HRESULT WINAPI transform_add(IMFTransform *self, DWORD count, DWORD *ids) { return count ? E_INVALIDARG : S_OK; }

/* ---- types ---- */

static HRESULT start_type(const GUID *subtype, IMFMediaType **out)
{
	const HRESULT status = MFCreateMediaType(out);
	if (SUCCEEDED(status)) {
		IMFMediaType_SetGUID(*out, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
		IMFMediaType_SetGUID(*out, &MF_MT_SUBTYPE, subtype);
	}
	return status;
}

static HRESULT WINAPI transform_input_type_at(IMFTransform *self, DWORD id, DWORD index, IMFMediaType **out)
{
	if (id || !out)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	return index < ARRAYSIZE(inputs) ? start_type(inputs[index], out) : MF_E_NO_MORE_TYPES;
}
