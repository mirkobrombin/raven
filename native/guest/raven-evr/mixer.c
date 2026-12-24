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

static HRESULT draw_sample(const mixer *self, IMFSample *from, IMFSample *to)
{
	IMFMediaBuffer *source, *target;
	IMF2DBuffer *flat;
	BYTE *first;
	LONG pitch;
	DWORD room;
	LONGLONG time;
	HRESULT status = IMFSample_ConvertToContiguousBuffer(from, &source);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = IMFSample_GetBufferByIndex(to, 0, &target))) {
		if (SUCCEEDED(IMFMediaBuffer_QueryInterface(target, &IID_IMF2DBuffer, (void **)&flat))) {
			if (SUCCEEDED(status = IMF2DBuffer_Lock2D(flat, &first, &pitch))) {
				status = draw_buffer(self, source, first, pitch);
				IMF2DBuffer_Unlock2D(flat);
			}
			IMF2DBuffer_Release(flat);
		} else if (SUCCEEDED(status = IMFMediaBuffer_Lock(target, &first, &room, NULL))) {
			status = room < self->width * self->height * 4 ? MF_E_BUFFERTOOSMALL : draw_buffer(self, source, first, (LONG)self->width * 4);
			IMFMediaBuffer_Unlock(target);
			if (SUCCEEDED(status))
				IMFMediaBuffer_SetCurrentLength(target, self->width * self->height * 4);
		}
		IMFMediaBuffer_Release(target);
	}
	IMFMediaBuffer_Release(source);
	if (SUCCEEDED(status) && SUCCEEDED(IMFSample_GetSampleTime(from, &time)))
		IMFSample_SetSampleTime(to, time);
	if (SUCCEEDED(status) && SUCCEEDED(IMFSample_GetSampleDuration(from, &time)))
		IMFSample_SetSampleDuration(to, time);
	return status;
}

/* Whether the one who asks wants the last picture once more. */
static BOOL asks_again(IMFSample *sample)
{
	IMFDesiredSample *desired;
	LONGLONG time, duration;
	BOOL asks;
	if (FAILED(IMFSample_QueryInterface(sample, &IID_IMFDesiredSample, (void **)&desired)))
		return FALSE;
	asks = IMFDesiredSample_GetDesiredSampleTimeAndDuration(desired, &time, &duration) == S_OK;
	IMFDesiredSample_Release(desired);
	return asks;
}

static HRESULT WINAPI transform_output(IMFTransform *face, DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER *data, DWORD *out)
{
	mixer *const self = of_transform(face);
	IMediaEventSink *events = NULL;
	HRESULT status;
	if (!count || !data || !out)
		return E_INVALIDARG;
	if (data->dwStreamID)
		return MF_E_INVALIDSTREAMNUMBER;
	if (!data->pSample)
		return E_INVALIDARG;
	*out = 0;
	EnterCriticalSection(&self->lock);
	if (!self->output)
		return leave(self, MF_E_TRANSFORM_TYPE_NOT_SET);
	if (!self->waiting)
		return leave(self, self->drawn && asks_again(data->pSample) ? draw_sample(self, self->drawn, data->pSample) : MF_E_TRANSFORM_NEED_MORE_INPUT);
	status = draw_sample(self, self->waiting, data->pSample);
	drop_sample(&self->drawn);
	self->drawn = self->waiting;
	self->waiting = NULL;
	if ((events = self->events))
		IMediaEventSink_AddRef(events);
	LeaveCriticalSection(&self->lock);
	if (events) {
		IMediaEventSink_Notify(events, EC_SAMPLE_NEEDED, 0, 0);
		IMediaEventSink_Release(events);
	}
	return status;
}

static IMFTransformVtbl transform_table = {
	transform_query, transform_reference, transform_release, transform_limits, transform_count, transform_ids, transform_input_info, transform_output_info,
	transform_attributes, transform_input_attributes, transform_output_attributes, transform_delete, transform_add, transform_input_type_at,
	transform_output_type_at, transform_set_input, transform_set_output, transform_input_type, transform_output_type, transform_input_status,
	transform_output_status, transform_bounds, transform_event, transform_message, transform_input, transform_output
};

/* ---- its place in the renderer ---- */

HRESULT device_kind(IID *out)
{
	if (!out)
		return E_POINTER;
	*out = IID_IDirect3DDevice9;
	return S_OK;
}

FACE(IMFVideoDeviceID, device)
static HRESULT WINAPI device_id(IMFVideoDeviceID *self, IID *out) { return device_kind(out); }
static IMFVideoDeviceIDVtbl device_table = {device_query, device_reference, device_release, device_id};

FACE(IMFTopologyServiceLookupClient, client)

static void set_events(mixer *self, IMediaEventSink *events)
{
	IMediaEventSink *old;
	EnterCriticalSection(&self->lock);
	old = self->events;
	self->events = events;
	LeaveCriticalSection(&self->lock);
	if (old)
		IMediaEventSink_Release(old);
}

static HRESULT WINAPI client_init(IMFTopologyServiceLookupClient *self, IMFTopologyServiceLookup *lookup)
{
	IMediaEventSink *events = NULL;
	DWORD count = 1;
	if (!lookup)
		return E_POINTER;
	IMFTopologyServiceLookup_LookupService(lookup, MF_SERVICE_LOOKUP_GLOBAL, 0, &MR_VIDEO_RENDER_SERVICE, &IID_IMediaEventSink, (void **)&events, &count);
	set_events(of_client(self), events);
	return S_OK;
}

static HRESULT WINAPI client_drop(IMFTopologyServiceLookupClient *self)
{
	set_events(of_client(self), NULL);
	return S_OK;
}

static IMFTopologyServiceLookupClientVtbl client_table = {client_query, client_reference, client_release, client_init, client_drop};

FACE(IMFGetService, services)

static HRESULT WINAPI services_get(IMFGetService *self, REFGUID service, REFIID iid, void **out)
{
	return same(service, &MR_VIDEO_MIXER_SERVICE) ? query(of_services(self), iid, out) : MF_E_UNSUPPORTED_SERVICE;
}

static IMFGetServiceVtbl services_table = {services_query, services_reference, services_release, services_get};

FACE(IMFVideoMixerControl, control)

static HRESULT WINAPI control_set_order(IMFVideoMixerControl *self, DWORD id, DWORD order) { return id ? MF_E_INVALIDSTREAMNUMBER : order ? E_INVALIDARG : S_OK; }

static HRESULT WINAPI control_order(IMFVideoMixerControl *self, DWORD id, DWORD *out)
{
	if (id || !out)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	*out = 0;
	return S_OK;
}

/* The first stream always fills the image. */
static HRESULT WINAPI control_set_place(IMFVideoMixerControl *self, DWORD id, const MFVideoNormalizedRect *place)
{
	if (id || !place)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	return memcmp(place, &of_control(self)->place, sizeof *place) ? E_INVALIDARG : S_OK;
}

static HRESULT WINAPI control_place(IMFVideoMixerControl *self, DWORD id, MFVideoNormalizedRect *out)
{
	if (id || !out)
		return id ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
	*out = of_control(self)->place;
	return S_OK;
}

static IMFVideoMixerControlVtbl control_table = {
	control_query, control_reference, control_release, control_set_order, control_order, control_set_place, control_place
};

HRESULT make_mixer(IMFTransform **out)
{
	mixer *const self = LocalAlloc(LPTR, sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	self->transform.lpVtbl = &transform_table;
	self->device.lpVtbl = &device_table;
	self->client.lpVtbl = &client_table;
	self->services.lpVtbl = &services_table;
	self->control.lpVtbl = &control_table;
	self->references = 1;
	self->place = (MFVideoNormalizedRect){0, 0, 1, 1};
	InitializeCriticalSection(&self->lock);
	if (FAILED(status = MFCreateAttributes(&self->attributes, 0)) || FAILED(status = MFCreateAttributes(&self->stream_attributes, 0))) {
		release(self);
		return status;
	}
	*out = &self->transform;
	return S_OK;
}
