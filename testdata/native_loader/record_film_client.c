/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * A recording as programs that capture make it: pictures packed by the filter that stands for an installed codec, in an AVI file longer than
 * the first index can hold. The exit code names the first check that failed. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <dshow.h>
#include <vfw.h>

enum { WIDTH = 64, HEIGHT = 48, FRAMES = 20, FRAME_TIME = 400000 };

/* ---- a pin that hands on what the test makes, which its filter owns ---- */

static const AM_MEDIA_TYPE *given_type;
static IBaseFilter *owner;

static HRESULT WINAPI pin_query(IPin *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IPin) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI pin_count(IPin *self) { return (void)self, 2; }
static HRESULT WINAPI pin_connect(IPin *self, IPin *peer, const AM_MEDIA_TYPE *type) { return (void)self, (void)peer, (void)type, E_NOTIMPL; }
static HRESULT WINAPI pin_plain(IPin *self) { return (void)self, S_OK; }
static HRESULT WINAPI pin_peer(IPin *self, IPin **out) { return (void)self, *out = NULL, VFW_E_NOT_CONNECTED; }
static HRESULT WINAPI pin_type(IPin *self, AM_MEDIA_TYPE *out)
{
	(void)self;
	*out = *given_type;
	if ((out->pbFormat = CoTaskMemAlloc(given_type->cbFormat)))
		memcpy(out->pbFormat, given_type->pbFormat, given_type->cbFormat);
	return S_OK;
}
static HRESULT WINAPI pin_info(IPin *self, PIN_INFO *out)
{
	(void)self;
	ZeroMemory(out, sizeof *out);
	out->dir = PINDIR_OUTPUT;
	out->pFilter = owner;
	IBaseFilter_AddRef(owner);
	return S_OK;
}
static HRESULT WINAPI pin_direction(IPin *self, PIN_DIRECTION *out) { return (void)self, *out = PINDIR_OUTPUT, S_OK; }
static HRESULT WINAPI pin_id(IPin *self, LPWSTR *out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_accepts(IPin *self, const AM_MEDIA_TYPE *type) { return (void)self, (void)type, S_OK; }
static HRESULT WINAPI pin_types(IPin *self, IEnumMediaTypes **out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_inside(IPin *self, IPin **pins, ULONG *count) { return (void)self, (void)pins, (void)count, E_NOTIMPL; }
static HRESULT WINAPI pin_segment(IPin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate) { return (void)self, (void)start, (void)stop, (void)rate, S_OK; }
static IPinVtbl source_table = {pin_query, pin_count, pin_count, pin_connect, pin_connect, pin_plain, pin_peer, pin_type, pin_info, pin_direction, pin_id,
	pin_accepts, pin_types, pin_inside, pin_plain, pin_plain, pin_plain, pin_segment};
static IPin source = {&source_table};

/* ---- filters ---- */

static IPin *pin_of(IBaseFilter *filter, PIN_DIRECTION wanted)
{
	IEnumPins *pins;
	IPin *pin;
	if (FAILED(IBaseFilter_EnumPins(filter, &pins)))
		return NULL;
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_DIRECTION direction;
		IPin_QueryDirection(pin, &direction);
		if (direction == wanted) {
			IEnumPins_Release(pins);
			return pin;
		}
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return NULL;
}

static BOOL join(IBaseFilter *from, IBaseFilter *to)
{
	IPin *const out = pin_of(from, PINDIR_OUTPUT), *const in = pin_of(to, PINDIR_INPUT);
	const BOOL joined = out && in && SUCCEEDED(IPin_Connect(out, in, NULL));
	if (out)
		IPin_Release(out);
	if (in)
		IPin_Release(in);
	return joined;
}

static AM_MEDIA_TYPE picture_type(VIDEOINFOHEADER *video, LONG width, LONG height)
{
	ZeroMemory(video, sizeof *video);
	video->AvgTimePerFrame = FRAME_TIME;
	video->bmiHeader = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), width, height, 1, 24, BI_RGB, (DWORD)(width * 3 * height), 0, 0, 0, 0};
	return (AM_MEDIA_TYPE){.majortype = MEDIATYPE_Video, .subtype = MEDIASUBTYPE_RGB24, .bFixedSizeSamples = TRUE, .lSampleSize = video->bmiHeader.biSizeImage,
		.formattype = FORMAT_VideoInfo, .cbFormat = sizeof *video, .pbFormat = (BYTE *)video};
}

/* The colour of a picture, blue first. */
static BYTE shade(int frame, int part) { return (BYTE)(part == 0 ? frame * 10 : part == 1 ? 128 : 40); }

/* Hands pictures of one colour to the first of the filters, which stand from the first to the file, and stops them. */
static int record(IBaseFilter **filters, int count, const AM_MEDIA_TYPE *type, int frames)
{
	ALLOCATOR_PROPERTIES wanted = {1, (LONG)type->lSampleSize, 1, 0}, actual;
	IMemAllocator *allocator = NULL;
	IMemInputPin *memory = NULL;
	IPin *const in = pin_of(filters[0], PINDIR_INPUT);
	int failed = 0;
	given_type = type;
	owner = filters[count - 1];
	if (!in || FAILED(IPin_ReceiveConnection(in, &source, type)) || FAILED(IPin_QueryInterface(in, &IID_IMemInputPin, (void **)&memory)))
		return 1;
	for (int index = 0; index + 1 < count; ++index)
		if (!join(filters[index], filters[index + 1]))
			return 2;
	if (FAILED(CoCreateInstance(&CLSID_MemoryAllocator, NULL, CLSCTX_INPROC_SERVER, &IID_IMemAllocator, (void **)&allocator)) ||
		FAILED(IMemAllocator_SetProperties(allocator, &wanted, &actual)) || FAILED(IMemAllocator_Commit(allocator)) ||
		FAILED(IMemInputPin_NotifyAllocator(memory, allocator, FALSE)))
		return 3;
	for (int index = count; index--;)
		if (FAILED(IBaseFilter_Run(filters[index], 0)))
			return 4;
	for (int frame = 0; frame < frames && !failed; ++frame) {
		REFERENCE_TIME start = (REFERENCE_TIME)frame * FRAME_TIME, stop = start + FRAME_TIME;
		IMediaSample *sample;
		BYTE *bytes;
		if (FAILED(IMemAllocator_GetBuffer(allocator, &sample, NULL, NULL, 0)))
			return 5;
		IMediaSample_GetPointer(sample, &bytes);
		for (int at = 0; at < WIDTH * HEIGHT * 3; ++at)
			bytes[at] = shade(frame, at % 3);
		IMediaSample_SetActualDataLength(sample, type->lSampleSize);
		IMediaSample_SetTime(sample, &start, &stop);
		IMediaSample_SetSyncPoint(sample, TRUE);
		if (IMemInputPin_Receive(memory, sample) != S_OK)
			failed = 6;
		IMediaSample_Release(sample);
	}
	if (FAILED(IPin_EndOfStream(in)))
		failed = failed ? failed : 7;
	for (int index = 0; index < count; ++index)
		IBaseFilter_Stop(filters[index]);
	IMemAllocator_Decommit(allocator);
	IMemAllocator_Release(allocator);
	IMemInputPin_Release(memory);
	IPin_Release(in);
	return failed;
}

/* The filter that writes the file, and the one before it; NULL for either when something is missing. */
static BOOL make_file(const WCHAR *path, BOOL old_index, IBaseFilter **mixer, IBaseFilter **writer)
{
	IFileSinkFilter *names;
	IConfigAviMux *settings;
	if (FAILED(CoCreateInstance(&CLSID_AviDest, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)mixer)) ||
		FAILED(CoCreateInstance(&CLSID_FileWriter, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)writer)) ||
		FAILED(IBaseFilter_QueryInterface(*writer, &IID_IFileSinkFilter, (void **)&names)) ||
		FAILED(IBaseFilter_QueryInterface(*mixer, &IID_IConfigAviMux, (void **)&settings)))
		return FALSE;
	DeleteFileW(path);
	const BOOL made = SUCCEEDED(IFileSinkFilter_SetFileName(names, path, NULL)) && SUCCEEDED(IConfigAviMux_SetOutputCompatibilityIndex(settings, old_index));
	IFileSinkFilter_Release(names);
	IConfigAviMux_Release(settings);
	return made;
}

/* ---- the codec among the installed ones ---- */

static BOOL value_is(IPropertyBag *bag, const WCHAR *name, const WCHAR *wanted)
{
	VARIANT value = {0};
	if (FAILED(IPropertyBag_Read(bag, name, &value, NULL)) || value.vt != VT_BSTR)
		return FALSE;
	const BOOL same = wanted ? !lstrcmpiW(value.bstrVal, wanted) : *value.bstrVal != 0;
	VariantClear(&value);
	return same;
}
