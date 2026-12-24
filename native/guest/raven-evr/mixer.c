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

/* The size and the pace of the input; what draws the output may choose another size. */
static HRESULT WINAPI transform_output_type_at(IMFTransform *face, DWORD id, DWORD index, IMFMediaType **out)
{
	static const GUID *const kept[] = {&MF_MT_FRAME_SIZE, &MF_MT_PIXEL_ASPECT_RATIO, &MF_MT_FRAME_RATE};
	mixer *const self = of_transform(face);
	UINT32 each;
	UINT64 value;
	HRESULT status;
	if (id || !out)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	if (index >= ARRAYSIZE(outputs))
		return MF_E_NO_MORE_TYPES;
	EnterCriticalSection(&self->lock);
	if (!self->input)
		return leave(self, MF_E_TRANSFORM_TYPE_NOT_SET);
	if (SUCCEEDED(status = start_type(outputs[index], out))) {
		for (each = 0; each < ARRAYSIZE(kept); ++each)
			if (SUCCEEDED(IMFMediaType_GetUINT64(self->input, kept[each], &value)))
				IMFMediaType_SetUINT64(*out, kept[each], value);
		if (FAILED(IMFMediaType_GetUINT64(*out, &MF_MT_PIXEL_ASPECT_RATIO, &value)))
			IMFMediaType_SetUINT64(*out, &MF_MT_PIXEL_ASPECT_RATIO, (UINT64)1 << 32 | 1);
		IMFMediaType_SetUINT32(*out, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
		IMFMediaType_SetUINT32(*out, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
	}
	return leave(self, status);
}

static HRESULT read_shape(IMFMediaType *type, picture *out)
{
	GUID major, subtype;
	UINT64 size;
	UINT32 stride, matrix;
	if (FAILED(IMFMediaType_GetMajorType(type, &major)) || !same(&major, &MFMediaType_Video) || FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)) ||
		memcmp(&subtype.Data2, &MFVideoFormat_RGB32.Data2, sizeof subtype - sizeof subtype.Data1) || !picture_known(subtype.Data1) ||
		FAILED(IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &size)))
		return MF_E_INVALIDMEDIATYPE;
	memset(out, 0, sizeof *out);
	out->format = subtype.Data1;
	out->width = (UINT32)(size >> 32);
	out->height = (UINT32)size;
	if (!out->width || !out->height || out->width > 16384 || out->height > 16384)
		return MF_E_INVALIDMEDIATYPE;
	if (SUCCEEDED(IMFMediaType_GetUINT32(type, &MF_MT_DEFAULT_STRIDE, &stride)))
		out->stride = (LONG)stride;
	else if (FAILED(MFGetStrideForBitmapInfoHeader(out->format, out->width, &out->stride)))
		return MF_E_INVALIDMEDIATYPE;
	out->high = SUCCEEDED(IMFMediaType_GetUINT32(type, &MF_MT_YUV_MATRIX, &matrix)) && matrix ? matrix == MFVideoTransferMatrix_BT709 : out->height >= 720;
	return S_OK;
}

static HRESULT WINAPI transform_set_input(IMFTransform *face, DWORD id, IMFMediaType *type, DWORD flags)
{
	mixer *const self = of_transform(face);
	picture shape = {0};
	HRESULT status;
	if (id)
		return MF_E_INVALIDSTREAMNUMBER;
	if (type && FAILED(status = read_shape(type, &shape)))
		return status;
	if (flags & MFT_SET_TYPE_TEST_ONLY)
		return S_OK;
	EnterCriticalSection(&self->lock);
	drop_sample(&self->waiting);
	drop_sample(&self->drawn);
	drop_type(&self->input);
	/* The output is chosen again for a picture of another size. */
	if (shape.width != self->shape.width || shape.height != self->shape.height)
		drop_type(&self->output);
	if ((self->input = type))
		IMFMediaType_AddRef(type);
	self->shape = shape;
	return leave(self, S_OK);
}

static HRESULT WINAPI transform_set_output(IMFTransform *face, DWORD id, IMFMediaType *type, DWORD flags)
{
	mixer *const self = of_transform(face);
	GUID subtype;
	UINT64 size = 0;
	if (id)
		return MF_E_INVALIDSTREAMNUMBER;
	if (type && (FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)) || (!same(&subtype, outputs[0]) && !same(&subtype, outputs[1])) ||
		FAILED(IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &size)) || !(size >> 32) || !(UINT32)size))
		return MF_E_INVALIDMEDIATYPE;
	EnterCriticalSection(&self->lock);
	if (type && !self->input)
		return leave(self, MF_E_TRANSFORM_TYPE_NOT_SET);
	if (!(flags & MFT_SET_TYPE_TEST_ONLY)) {
		drop_type(&self->output);
		if ((self->output = type))
			IMFMediaType_AddRef(type);
		self->width = (UINT32)(size >> 32);
		self->height = (UINT32)size;
	}
	return leave(self, S_OK);
}

static HRESULT current(mixer *self, DWORD id, IMFMediaType *const *type, IMFMediaType **out)
{
	if (id || !out)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	EnterCriticalSection(&self->lock);
	if ((*out = *type))
		IMFMediaType_AddRef(*out);
	return leave(self, *out ? S_OK : MF_E_TRANSFORM_TYPE_NOT_SET);
}

static HRESULT WINAPI transform_input_type(IMFTransform *self, DWORD id, IMFMediaType **out) { return current(of_transform(self), id, &of_transform(self)->input, out); }
static HRESULT WINAPI transform_output_type(IMFTransform *self, DWORD id, IMFMediaType **out) { return current(of_transform(self), id, &of_transform(self)->output, out); }

/* ---- pictures ---- */

static HRESULT WINAPI transform_input_status(IMFTransform *face, DWORD id, DWORD *out)
{
	mixer *const self = of_transform(face);
	if (id || !out)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	EnterCriticalSection(&self->lock);
	*out = self->waiting ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
	return leave(self, self->input ? S_OK : MF_E_TRANSFORM_TYPE_NOT_SET);
}

static HRESULT WINAPI transform_output_status(IMFTransform *face, DWORD *out)
{
	mixer *const self = of_transform(face);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	*out = self->waiting ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
	return leave(self, self->output ? S_OK : MF_E_TRANSFORM_TYPE_NOT_SET);
}

static HRESULT WINAPI transform_bounds(IMFTransform *self, LONGLONG lower, LONGLONG upper) { return E_NOTIMPL; }
static HRESULT WINAPI transform_event(IMFTransform *self, DWORD id, IMFMediaEvent *event) { return E_NOTIMPL; }

static HRESULT WINAPI transform_message(IMFTransform *face, MFT_MESSAGE_TYPE message, ULONG_PTR value)
{
	mixer *const self = of_transform(face);
	if (message == MFT_MESSAGE_SET_D3D_MANAGER)
		return S_OK;
	if (message == MFT_MESSAGE_COMMAND_FLUSH) {
		EnterCriticalSection(&self->lock);
		drop_sample(&self->waiting);
		LeaveCriticalSection(&self->lock);
	}
	return S_OK;
}

static HRESULT WINAPI transform_input(IMFTransform *face, DWORD id, IMFSample *sample, DWORD flags)
{
	mixer *const self = of_transform(face);
	if (id || !sample)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	EnterCriticalSection(&self->lock);
	if (!self->input)
		return leave(self, MF_E_TRANSFORM_TYPE_NOT_SET);
	if (self->waiting)
		return leave(self, MF_E_NOTACCEPTING);
	self->waiting = sample;
	IMFSample_AddRef(sample);
	return leave(self, S_OK);
}

/* Draws the bytes of a buffer into the target. */
static HRESULT draw_buffer(const mixer *self, IMFMediaBuffer *buffer, BYTE *to, LONG pitch)
{
	picture shown = self->shape;
	IMF2DBuffer *flat;
	BYTE *first;
	DWORD length;
	HRESULT status;
	if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buffer, &IID_IMF2DBuffer, (void **)&flat))) {
		if (SUCCEEDED(status = IMF2DBuffer_Lock2D(flat, &first, &shown.stride))) {
			shown.bytes = first;
			status = draw_picture(&shown, to, pitch, self->width, self->height);
			IMF2DBuffer_Unlock2D(flat);
		}
		IMF2DBuffer_Release(flat);
		return status;
	}
	if (FAILED(status = IMFMediaBuffer_Lock(buffer, &first, NULL, &length)))
		return status;
	if (length < picture_size(shown.format, shown.height, shown.stride))
		status = MF_E_BUFFERTOOSMALL;
	else {
		shown.bytes = shown.stride < 0 ? first + (SIZE_T)(shown.height - 1) * -shown.stride : first;
		status = draw_picture(&shown, to, pitch, self->width, self->height);
	}
	IMFMediaBuffer_Unlock(buffer);
	return status;
}
