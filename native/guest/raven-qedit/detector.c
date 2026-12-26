/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qedit component: the object that tells what is in a media file, and takes single pictures out of it. */
#include "qedit.h"
#include "../raven-evr/pixels.h"

typedef struct {
	IMediaDet face;
	joint joint;
	/* The filter that is looked at, and the file it was made for, if any. */
	IBaseFilter *filter;
	BSTR file;
	IGraphBuilder *graph;
	/* The stream that is asked about, and the grabber behind it once pictures are taken. */
	LONG current;
	ISampleGrabber *grabber;
} detector;

/* ---- pins ---- */

/* An output pin of the filter by its place, or how many there are when `out` is NULL. */
static LONG output_of(IBaseFilter *filter, LONG wanted, IPin **out)
{
	IEnumPins *pins;
	IPin *pin;
	LONG count = 0;
	if (!filter || FAILED(IBaseFilter_EnumPins(filter, &pins)))
		return 0;
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_DIRECTION direction;
		if (SUCCEEDED(IPin_QueryDirection(pin, &direction)) && direction == PINDIR_OUTPUT && count++ == wanted && out) {
			*out = pin;
			break;
		}
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return count;
}

static HRESULT current_pin(const detector *self, IPin **out)
{
	*out = NULL;
	if (!self->filter)
		return E_INVALIDARG;
	output_of(self->filter, self->current, out);
	return *out ? S_OK : E_INVALIDARG;
}

static HRESULT type_of(const detector *self, AM_MEDIA_TYPE **out)
{
	IEnumMediaTypes *types;
	IPin *pin;
	HRESULT status = current_pin(self, &pin);
	*out = NULL;
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = IPin_EnumMediaTypes(pin, &types))) {
		status = IEnumMediaTypes_Next(types, 1, out, NULL) == S_OK ? S_OK : VFW_E_NO_TYPES;
		IEnumMediaTypes_Release(types);
	}
	IPin_Release(pin);
	return status;
}

/* ---- the graph ---- */

static void forget(detector *self)
{
	IMediaControl *control;
	if (self->graph && SUCCEEDED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaControl, (void **)&control))) {
		IMediaControl_Stop(control);
		IMediaControl_Release(control);
	}
	if (self->grabber)
		ISampleGrabber_Release(self->grabber);
	if (self->filter)
		IBaseFilter_Release(self->filter);
	if (self->graph)
		IGraphBuilder_Release(self->graph);
	SysFreeString(self->file);
	self->grabber = NULL;
	self->filter = NULL;
	self->graph = NULL;
	self->file = NULL;
	self->current = 0;
}

static HRESULT make(REFCLSID identity, REFIID iid, void **out) { return CoCreateInstance(identity, NULL, CLSCTX_INPROC_SERVER, iid, out); }

/* Puts the filter that takes the file apart behind the one that reads it. */
static HRESULT open_file(detector *self, const WCHAR *path)
{
	IBaseFilter *source;
	IPin *from = NULL, *to = NULL;
	HRESULT status = IGraphBuilder_AddSourceFilter(self->graph, path, L"Source", &source);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = make(&CLSID_AviSplitter, &IID_IBaseFilter, (void **)&self->filter)) &&
		SUCCEEDED(status = IGraphBuilder_AddFilter(self->graph, self->filter, L"Splitter"))) {
		IEnumPins *pins;
		output_of(source, 0, &from);
		/* Before it is connected the splitter has its input alone. */
		if (SUCCEEDED(status = IBaseFilter_EnumPins(self->filter, &pins))) {
			IEnumPins_Next(pins, 1, &to, NULL);
			IEnumPins_Release(pins);
			status = from && to ? IGraphBuilder_ConnectDirect(self->graph, from, to, NULL) : E_FAIL;
		}
	}
	if (from)
		IPin_Release(from);
	if (to)
		IPin_Release(to);
	IBaseFilter_Release(source);
	return status;
}

/* ---- identity ---- */

static HRESULT query_detector(detector *self, REFIID iid, void **out) { return query_joint(&self->joint, iid, out); }
static ULONG reference_detector(detector *self) { return reference_joint(&self->joint); }
static ULONG release_detector(detector *self) { return release_joint(&self->joint); }

static HRESULT find_in_detector(void *owner, REFIID iid, void **out)
{
	detector *const mine = owner;
	if (!same(iid, &IID_IMediaDet))
		return E_NOINTERFACE;
	*out = &mine->face;
	return reference_detector(mine), S_OK;
}

static void destroy_detector(void *owner)
{
	forget(owner);
	LocalFree(owner);
}

FACE_OF(detector, IMediaDet, face, query_detector, reference_detector, release_detector)

/* ---- what is looked at ---- */

static HRESULT WINAPI face_filter(IMediaDet *self, IUnknown **out)
{
	detector *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	if ((*out = (IUnknown *)mine->filter))
		IUnknown_AddRef(*out);
	return mine->filter ? S_OK : S_FALSE;
}

static HRESULT WINAPI face_put_filter(IMediaDet *self, IUnknown *filter)
{
	detector *const mine = of_face(self);
	IBaseFilter *given;
	HRESULT status;
	if (!filter)
		return E_POINTER;
	if (FAILED(status = IUnknown_QueryInterface(filter, &IID_IBaseFilter, (void **)&given)))
		return status;
	forget(mine);
	mine->filter = given;
	if (SUCCEEDED(status = make(&CLSID_FilterGraph, &IID_IGraphBuilder, (void **)&mine->graph)))
		status = IGraphBuilder_AddFilter(mine->graph, given, L"Source");
	return status;
}

static HRESULT WINAPI face_file(IMediaDet *self, BSTR *out)
{
	const detector *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	*out = mine->file ? SysAllocString(mine->file) : NULL;
	return mine->file ? *out ? S_OK : E_OUTOFMEMORY : S_FALSE;
}

static HRESULT WINAPI face_put_file(IMediaDet *self, BSTR path)
{
	detector *const mine = of_face(self);
	HRESULT status;
	if (!path)
		return E_POINTER;
	forget(mine);
	if (SUCCEEDED(status = make(&CLSID_FilterGraph, &IID_IGraphBuilder, (void **)&mine->graph)) && SUCCEEDED(status = open_file(mine, path)))
		mine->file = SysAllocString(path);
	if (FAILED(status))
		forget(mine);
	return status;
}

/* ---- streams ---- */

static HRESULT WINAPI face_streams(IMediaDet *self, LONG *out)
{
	const detector *const mine = of_face(self);
	if (!out)
		return E_POINTER;
	if (!mine->filter)
		return E_INVALIDARG;
	*out = output_of(mine->filter, -1, NULL);
	return S_OK;
}

static HRESULT WINAPI face_current(IMediaDet *self, LONG *out)
{
	return !out ? E_POINTER : of_face(self)->filter ? (*out = of_face(self)->current, S_OK) : E_INVALIDARG;
}

static HRESULT WINAPI face_put_current(IMediaDet *self, LONG index)
{
	detector *const mine = of_face(self);
	if (!mine->filter || index < 0 || index >= output_of(mine->filter, -1, NULL))
		return E_INVALIDARG;
	mine->current = index;
	return S_OK;
}

static HRESULT WINAPI face_type(IMediaDet *self, GUID *out)
{
	AM_MEDIA_TYPE *type;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (SUCCEEDED(status = type_of(of_face(self), &type))) {
		*out = type->majortype;
		delete_type(type);
	}
	return status;
}

static HRESULT WINAPI face_type_text(IMediaDet *self, BSTR *out)
{
	WCHAR text[40];
	GUID kind;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (FAILED(status = face_type(self, &kind)))
		return status;
	StringFromGUID2(&kind, text, ARRAYSIZE(text));
	return (*out = SysAllocString(text)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI face_length(IMediaDet *self, double *out)
{
	IMediaSeeking *seeking;
	LONGLONG duration;
	IPin *pin;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (FAILED(status = current_pin(of_face(self), &pin)))
		return status;
	if (SUCCEEDED(status = IPin_QueryInterface(pin, &IID_IMediaSeeking, (void **)&seeking))) {
		if (SUCCEEDED(status = IMediaSeeking_GetDuration(seeking, &duration)))
			*out = duration / 10000000.0;
		IMediaSeeking_Release(seeking);
	}
	IPin_Release(pin);
	return status;
}

static HRESULT WINAPI face_media_type(IMediaDet *self, AM_MEDIA_TYPE *out)
{
	AM_MEDIA_TYPE *type;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (SUCCEEDED(status = type_of(of_face(self), &type))) {
		status = copy_type(out, type);
		delete_type(type);
	}
	return status;
}

static HRESULT WINAPI face_rate(IMediaDet *self, double *out)
{
	AM_MEDIA_TYPE *type;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (FAILED(status = type_of(of_face(self), &type)))
		return status;
	*out = 0;
	if (!picture_of(type))
		status = VFW_E_INVALIDMEDIATYPE;
	else if (((const VIDEOINFOHEADER *)type->pbFormat)->AvgTimePerFrame)
		*out = 10000000.0 / ((const VIDEOINFOHEADER *)type->pbFormat)->AvgTimePerFrame;
	delete_type(type);
	return status;
}

/* ---- pictures ---- */

static HRESULT connect_filter(detector *self, IPin *from, IBaseFilter *to)
{
	IPin *input = NULL;
	IEnumPins *pins;
	HRESULT status = IBaseFilter_EnumPins(to, &pins);
	if (FAILED(status))
		return status;
	/* Both filters behind the stream have their input first. */
	IEnumPins_Next(pins, 1, &input, NULL);
	IEnumPins_Release(pins);
	if (!input)
		return E_FAIL;
	status = IGraphBuilder_ConnectDirect(self->graph, from, input, NULL);
	IPin_Release(input);
	return status;
}

/* The first stream of video, with a grabber of 24-bit pictures and a renderer that shows nothing behind it. */
static HRESULT take_pictures(detector *self)
{
	const AM_MEDIA_TYPE wanted = {.majortype = MEDIATYPE_Video, .subtype = MEDIASUBTYPE_RGB24, .formattype = FORMAT_VideoInfo};
	IBaseFilter *grabber = NULL, *nothing = NULL;
	IPin *from = NULL, *behind = NULL;
	AM_MEDIA_TYPE *type;
	HRESULT status;
	if (self->grabber)
		return S_OK;
	if (FAILED(status = type_of(self, &type)))
		return status;
	status = same(&type->majortype, &MEDIATYPE_Video) ? S_OK : VFW_E_INVALIDMEDIATYPE;
	delete_type(type);
	if (SUCCEEDED(status) && SUCCEEDED(status = new_grabber(&CLSID_SampleGrabber, NULL, &IID_IBaseFilter, (void **)&grabber)) &&
		SUCCEEDED(status = new_sink(&CLSID_NullRenderer, NULL, &IID_IBaseFilter, (void **)&nothing)) &&
		SUCCEEDED(status = IBaseFilter_QueryInterface(grabber, &IID_ISampleGrabber, (void **)&self->grabber))) {
		ISampleGrabber_SetMediaType(self->grabber, &wanted);
		ISampleGrabber_SetBufferSamples(self->grabber, TRUE);
		IGraphBuilder_AddFilter(self->graph, grabber, L"Grabber");
		IGraphBuilder_AddFilter(self->graph, nothing, L"Nothing");
		if (SUCCEEDED(status = current_pin(self, &from)) && SUCCEEDED(status = connect_filter(self, from, grabber))) {
			output_of(grabber, 0, &behind);
			status = behind ? connect_filter(self, behind, nothing) : E_FAIL;
		}
		if (FAILED(status)) {
			IGraphBuilder_RemoveFilter(self->graph, grabber);
			IGraphBuilder_RemoveFilter(self->graph, nothing);
			ISampleGrabber_Release(self->grabber);
			self->grabber = NULL;
		}
	}
	if (from)
		IPin_Release(from);
	if (behind)
		IPin_Release(behind);
	if (grabber)
		IBaseFilter_Release(grabber);
	if (nothing)
		IBaseFilter_Release(nothing);
	return status;
}

/* Holds the graph at a time of the media, with the picture of that time in the grabber. */
static HRESULT hold_at(detector *self, double seconds)
{
	LONGLONG time = (LONGLONG)(seconds * 10000000);
	IMediaControl *control;
	IMediaSeeking *seeking;
	OAFilterState state;
	HRESULT status = take_pictures(self);
	if (FAILED(status))
		return status;
	if (FAILED(status = IGraphBuilder_QueryInterface(self->graph, &IID_IMediaControl, (void **)&control)))
		return status;
	if (SUCCEEDED(status = IGraphBuilder_QueryInterface(self->graph, &IID_IMediaSeeking, (void **)&seeking))) {
		IMediaControl_Stop(control);
		if (SUCCEEDED(status = IMediaSeeking_SetPositions(seeking, &time, AM_SEEKING_AbsolutePositioning, NULL, AM_SEEKING_NoPositioning)) &&
			SUCCEEDED(status = IMediaControl_Pause(control)))
			status = IMediaControl_GetState(control, 10000, &state) == S_OK ? S_OK : VFW_E_TIMEOUT;
		IMediaSeeking_Release(seeking);
	}
	IMediaControl_Release(control);
	return status;
}

/* The held picture at another size, with 24 bits a pixel and the last line first. */
static HRESULT scale(const BYTE *bytes, const BITMAPINFOHEADER *from, BYTE *to, LONG width, LONG height)
{
	const LONG lines = magnitude(from->biHeight), stride = (from->biWidth * 3 + 3) & ~3, pitch = (width * 3 + 3) & ~3;
	/* The lines are turned around on both sides, so they keep their order. */
	const picture given = {.format = D3DFMT_R8G8B8, .bytes = bytes, .width = from->biWidth, .height = lines, .stride = stride};
	DWORD *const room = LocalAlloc(LMEM_FIXED, (SIZE_T)width * height * sizeof *room);
	HRESULT status;
	LONG x, y;
	if (!room)
		return E_OUTOFMEMORY;
	if (SUCCEEDED(status = draw_picture(&given, (BYTE *)room, width * sizeof *room, width, height)))
		for (y = 0; y < height; ++y)
			for (x = 0; x < width; ++x)
				memcpy(to + (SIZE_T)y * pitch + x * 3, room + (SIZE_T)y * width + x, 3);
	LocalFree(room);
	return status;
}

static HRESULT WINAPI face_bits(IMediaDet *self, double time, LONG *size, char *out, LONG width, LONG height)
{
	detector *const mine = of_face(self);
	const LONG pitch = (width * 3 + 3) & ~3;
	const LONG needs = sizeof(BITMAPINFOHEADER) + pitch * height;
	AM_MEDIA_TYPE type;
	LONG held = 0;
	BYTE *bytes;
	HRESULT status;
	if (width <= 0 || height <= 0 || (!out && !size))
		return E_INVALIDARG;
	if (!out)
		return *size = needs, S_OK;
	if (FAILED(status = hold_at(mine, time)) || FAILED(status = ISampleGrabber_GetCurrentBuffer(mine->grabber, &held, NULL)))
		return status;
	if (FAILED(status = ISampleGrabber_GetConnectedMediaType(mine->grabber, &type)))
		return status;
	if (!(bytes = LocalAlloc(LMEM_FIXED, held)))
		status = E_OUTOFMEMORY;
	else if (SUCCEEDED(status = ISampleGrabber_GetCurrentBuffer(mine->grabber, &held, (LONG *)bytes))) {
		const BITMAPINFOHEADER header = {sizeof header, width, height, 1, 24, BI_RGB, pitch * height, 0, 0, 0, 0};
		memset(out, 0, needs);
		memcpy(out, &header, sizeof header);
		status = scale(bytes, picture_of(&type), (BYTE *)out + sizeof header, width, height);
	}
	LocalFree(bytes);
	clear_type(&type);
	return status;
}

static HRESULT WINAPI face_write(IMediaDet *self, double time, LONG width, LONG height, BSTR path)
{
	BITMAPFILEHEADER head = {.bfType = 0x4d42, .bfOffBits = sizeof head + sizeof(BITMAPINFOHEADER)};
	LONG size = 0;
	DWORD written;
	HANDLE file;
	char *bytes;
	HRESULT status;
	if (!path)
		return E_POINTER;
	if (FAILED(status = face_bits(self, time, &size, NULL, width, height)))
		return status;
	if (!(bytes = LocalAlloc(LMEM_FIXED, size)))
		return E_OUTOFMEMORY;
	head.bfSize = sizeof head + size;
	if (SUCCEEDED(status = face_bits(self, time, &size, bytes, width, height))) {
		file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (file == INVALID_HANDLE_VALUE || !WriteFile(file, &head, sizeof head, &written, NULL) || !WriteFile(file, bytes, size, &written, NULL))
			status = HRESULT_FROM_WIN32(GetLastError());
		if (file != INVALID_HANDLE_VALUE)
			CloseHandle(file);
	}
	LocalFree(bytes);
	return status;
}

static HRESULT WINAPI face_grabber(IMediaDet *self, ISampleGrabber **out)
{
	if (!out)
		return E_POINTER;
	if (!(*out = of_face(self)->grabber))
		return E_NOINTERFACE;
	ISampleGrabber_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI face_enter(IMediaDet *self, double time) { return hold_at(of_face(self), max(time, 0.0)); }

static IMediaDetVtbl face_table = {face_query, face_reference, face_release, face_filter, face_put_filter, face_streams, face_current, face_put_current,
	face_type, face_type_text, face_length, face_file, face_put_file, face_bits, face_write, face_media_type, face_grabber, face_rate, face_enter};

HRESULT new_detector(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	detector *const made = LocalAlloc(LPTR, sizeof *made);
	(void)identity;
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	open_joint(&made->joint, made, outer, find_in_detector, destroy_detector);
	return hand_out(&made->joint, iid, out);
}
