/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qedit component: the object that tells what is in a media file, and takes single pictures out of it. */
#include "qedit.h"
#include "../raven-evr/pixels.h"

typedef struct {
	IMediaDet face;
	LONG references;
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

static ULONG reference_detector(detector *self) { return InterlockedIncrement(&self->references); }

static ULONG release_detector(detector *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		forget(self);
		LocalFree(self);
	}
	return left;
}

static HRESULT query_detector(detector *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMediaDet) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference_detector(self);
	return S_OK;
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
