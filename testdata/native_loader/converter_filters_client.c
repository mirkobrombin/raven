/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The filters of DirectShow that change a stream: sound through the codecs of the system, pictures through its video codecs, and the one that
 * turns the colours of plain pictures into others. Their pins, the types they take and give, and what comes out. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <mmreg.h>
#include <dshow.h>
#include <dvdmedia.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "converter_filters_answers.inc"
#endif

DEFINE_GUID(class_sound, 0x6a08cf80, 0x0e18, 0x11cf, 0xa2, 0x4d, 0x00, 0x20, 0xaf, 0xd7, 0x97, 0x67);
DEFINE_GUID(class_pictures, 0xcf49d4e0, 0x1115, 0x11ce, 0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70);
DEFINE_GUID(class_colours, 0x1643e180, 0x90f5, 0x11ce, 0x97, 0xd5, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a);
DEFINE_GUID(kind_cram, 0x4d415243, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(kind_none, 0x31313131, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);

/* ---- a pin that the filter believes to be connected to ---- */

static const AM_MEDIA_TYPE *given_type;
/* The filter that both pins say they belong to. */
static IBaseFilter *neighbour;

/* Who asks for a type frees its format. */
static void copy_type(AM_MEDIA_TYPE *out, const AM_MEDIA_TYPE *from)
{
	*out = *from;
	out->pUnk = NULL;
	if ((out->pbFormat = CoTaskMemAlloc(from->cbFormat)))
		memcpy(out->pbFormat, from->pbFormat, from->cbFormat);
}

static HRESULT WINAPI pin_query(IPin *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IPin) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI pin_count(IPin *self) { return (void)self, 2; }
static HRESULT WINAPI pin_connect(IPin *self, IPin *peer, const AM_MEDIA_TYPE *type) { return (void)self, (void)peer, (void)type, E_NOTIMPL; }
static HRESULT WINAPI pin_disconnect(IPin *self) { return (void)self, S_OK; }
static HRESULT WINAPI pin_peer(IPin *self, IPin **out) { return (void)self, *out = NULL, VFW_E_NOT_CONNECTED; }
static HRESULT WINAPI pin_type(IPin *self, AM_MEDIA_TYPE *out) { return (void)self, copy_type(out, given_type), S_OK; }
static HRESULT WINAPI pin_direction(IPin *self, PIN_DIRECTION *out) { return (void)self, *out = PINDIR_OUTPUT, S_OK; }
static HRESULT WINAPI pin_id(IPin *self, LPWSTR *out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_accepts(IPin *self, const AM_MEDIA_TYPE *type) { return (void)self, (void)type, S_OK; }
static HRESULT WINAPI pin_types(IPin *self, IEnumMediaTypes **out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_inside(IPin *self, IPin **pins, ULONG *count) { return (void)self, (void)pins, (void)count, E_NOTIMPL; }
static HRESULT WINAPI pin_plain(IPin *self) { return (void)self, S_OK; }
static HRESULT WINAPI pin_segment(IPin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate) { return (void)self, (void)start, (void)stop, (void)rate, S_OK; }

static HRESULT WINAPI pin_info(IPin *self, PIN_INFO *out)
{
	(void)self;
	ZeroMemory(out, sizeof *out);
	out->dir = PINDIR_OUTPUT;
	out->pFilter = neighbour;
	IBaseFilter_AddRef(neighbour);
	return S_OK;
}

static HRESULT WINAPI sink_info(IPin *self, PIN_INFO *out)
{
	pin_info(self, out);
	out->dir = PINDIR_INPUT;
	return S_OK;
}

static IPinVtbl source_table = {pin_query, pin_count, pin_count, pin_connect, pin_connect, pin_disconnect, pin_peer, pin_type, pin_info, pin_direction, pin_id,
	pin_accepts, pin_types, pin_inside, pin_plain, pin_plain, pin_plain, pin_segment};
static IPin source = {&source_table};

/* ---- the pin behind the filter, which writes down what it gets ---- */

static UINT sum_of(const BYTE *bytes, LONG size)
{
	UINT sum = 2166136261u;
	for (LONG at = 0; at < size; ++at)
		sum = (sum ^ bytes[at]) * 16777619u;
	return sum;
}

static void tell_type(const AM_MEDIA_TYPE *type);
static IPin sink;
static IMemInputPin sink_memory;
static AM_MEDIA_TYPE sink_type;

static HRESULT WINAPI sink_query(IPin *self, REFIID iid, void **out)
{
	(void)self;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IPin) ? (void *)&sink : IsEqualGUID(iid, &IID_IMemInputPin) ? (void *)&sink_memory : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT WINAPI sink_direction(IPin *self, PIN_DIRECTION *out) { return (void)self, *out = PINDIR_INPUT, S_OK; }
static HRESULT WINAPI sink_receive_type(IPin *self, IPin *peer, const AM_MEDIA_TYPE *type)
{
	(void)self, (void)peer;
	note(" given");
	tell_type(type);
	return S_OK;
}

static HRESULT WINAPI sink_type_of(IPin *self, AM_MEDIA_TYPE *out) { return (void)self, copy_type(out, &sink_type), S_OK; }
static HRESULT WINAPI sink_end(IPin *self) { return (void)self, note(" [end]"), S_OK; }
static HRESULT WINAPI sink_begin_flush(IPin *self) { return (void)self, note(" [flush]"), S_OK; }
static HRESULT WINAPI sink_end_flush(IPin *self) { return (void)self, note(" [flushed]"), S_OK; }

static HRESULT WINAPI sink_segment(IPin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate)
{
	(void)self;
	note(" [segment %d %d %d]", (int)start, (int)stop, (int)(rate * 100));
	return S_OK;
}

static IPinVtbl sink_table = {sink_query, pin_count, pin_count, pin_connect, sink_receive_type, pin_disconnect, pin_peer, sink_type_of, sink_info, sink_direction, pin_id,
	pin_accepts, pin_types, pin_inside, sink_end, sink_begin_flush, sink_end_flush, sink_segment};
static IPin sink = {&sink_table};

static HRESULT WINAPI memory_query(IMemInputPin *self, REFIID iid, void **out) { return (void)self, sink_query(&sink, iid, out); }
static ULONG WINAPI memory_count(IMemInputPin *self) { return (void)self, 2; }
static HRESULT WINAPI memory_allocator(IMemInputPin *self, IMemAllocator **out) { return (void)self, *out = NULL, VFW_E_NO_ALLOCATOR; }

static HRESULT WINAPI memory_told(IMemInputPin *self, IMemAllocator *allocator, BOOL read_only)
{
	ALLOCATOR_PROPERTIES actual = {0};
	(void)self;
	const HRESULT status = IMemAllocator_GetProperties(allocator, &actual);
	note("  between %x %d %d", (UINT)status, (int)actual.cBuffers, (int)actual.cbBuffer);
	note(" %d %d %d\n", (int)actual.cbAlign, (int)actual.cbPrefix, read_only);
	return S_OK;
}

static HRESULT WINAPI memory_asks(IMemInputPin *self, ALLOCATOR_PROPERTIES *out) { return (void)self, (void)out, E_NOTIMPL; }

static HRESULT WINAPI memory_receive(IMemInputPin *self, IMediaSample *sample)
{
	REFERENCE_TIME start = -1, stop = -1;
	LONGLONG first = -1, last = -1;
	AM_MEDIA_TYPE *changed = NULL;
	BYTE *bytes;
	(void)self;
	const LONG size = IMediaSample_GetActualDataLength(sample);
	const HRESULT timed = IMediaSample_GetTime(sample, &start, &stop);
	IMediaSample_GetPointer(sample, &bytes);
	note("  got %d", (int)size);
	note(" sum %08x", sum_of(bytes, size));
	for (LONG at = 0; at < size && at < 12; ++at)
		note(" %02x", bytes[at]);
	note(" time %x %d %d", (UINT)timed, (int)start, (int)stop);
	const HRESULT media = IMediaSample_GetMediaTime(sample, &first, &last);
	note(" media %x %d %d", (UINT)media, (int)first, (int)last);
	note(" marks %d", IMediaSample_IsSyncPoint(sample) == S_OK);
	note("%d", IMediaSample_IsPreroll(sample) == S_OK);
	note("%d", IMediaSample_IsDiscontinuity(sample) == S_OK);
	note(" type %x\n", (UINT)IMediaSample_GetMediaType(sample, &changed));
	return S_OK;
}

static HRESULT WINAPI memory_receive_more(IMemInputPin *self, IMediaSample **samples, LONG count, LONG *done)
{
	for (*done = 0; *done < count; ++*done)
		memory_receive(self, samples[*done]);
	return S_OK;
}

static HRESULT WINAPI memory_blocks(IMemInputPin *self) { return (void)self, S_FALSE; }
static IMemInputPinVtbl memory_table = {memory_query, memory_count, memory_count, memory_allocator, memory_told, memory_asks, memory_receive, memory_receive_more, memory_blocks};
static IMemInputPin sink_memory = {&memory_table};

/* ---- types ---- */

static void tell_type(const AM_MEDIA_TYPE *type)
{
	note(" %08x %08x", (UINT)type->majortype.Data1, (UINT)type->subtype.Data1);
	note(" fixed %d compressed %d size %d", type->bFixedSizeSamples, type->bTemporalCompression, (int)type->lSampleSize);
	note(" format %08x %d", (UINT)type->formattype.Data1, (int)type->cbFormat);
	if (IsEqualGUID(&type->formattype, &FORMAT_WaveFormatEx) && type->pbFormat) {
		const WAVEFORMATEX *const wave = (const WAVEFORMATEX *)type->pbFormat;
		note(" wave %x %d %d", wave->wFormatTag, wave->nChannels, (int)wave->nSamplesPerSec);
		note(" %d %d %d", (int)wave->nAvgBytesPerSec, wave->nBlockAlign, wave->wBitsPerSample);
	} else if (IsEqualGUID(&type->formattype, &FORMAT_VideoInfo) && type->pbFormat) {
		const VIDEOINFOHEADER *const video = (const VIDEOINFOHEADER *)type->pbFormat;
		const BITMAPINFOHEADER *const picture = &video->bmiHeader;
		note(" from %d %d %d %d", (int)video->rcSource.left, (int)video->rcSource.top, (int)video->rcSource.right, (int)video->rcSource.bottom);
		note(" to %d %d %d %d", (int)video->rcTarget.left, (int)video->rcTarget.top, (int)video->rcTarget.right, (int)video->rcTarget.bottom);
		note(" rate %d %d %d", (int)video->dwBitRate, (int)video->dwBitErrorRate, (int)video->AvgTimePerFrame);
		note(" picture %d %d %d", (int)picture->biSize, (int)picture->biWidth, (int)picture->biHeight);
		note(" %d %d %x", picture->biPlanes, picture->biBitCount, (UINT)picture->biCompression);
		note(" %d %d %d", (int)picture->biSizeImage, (int)picture->biClrUsed, (int)picture->biClrImportant);
		if (type->cbFormat > sizeof *video)
			note(" rest %08x", sum_of(type->pbFormat + sizeof *video, type->cbFormat - sizeof *video));
	}
	note("\n");
}

static void free_type(AM_MEDIA_TYPE *type)
{
	if (type->pbFormat)
		CoTaskMemFree(type->pbFormat);
	if (type->pUnk)
		IUnknown_Release(type->pUnk);
	CoTaskMemFree(type);
}

static AM_MEDIA_TYPE *type_at(IPin *pin, int index)
{
	IEnumMediaTypes *types = NULL;
	AM_MEDIA_TYPE *found = NULL;
	if (FAILED(IPin_EnumMediaTypes(pin, &types)) || !types)
		return NULL;
	if (index)
		IEnumMediaTypes_Skip(types, index);
	if (IEnumMediaTypes_Next(types, 1, &found, NULL) != S_OK)
		found = NULL;
	IEnumMediaTypes_Release(types);
	return found;
}

static void tell_types(IPin *pin, const char *name)
{
	IEnumMediaTypes *types = NULL;
	const HRESULT status = IPin_EnumMediaTypes(pin, &types);
	note(" %s types %x", name, (UINT)status);
	if (SUCCEEDED(status) && types) {
		AM_MEDIA_TYPE *found;
		ULONG given = 9;
		note(" first %x", (UINT)IEnumMediaTypes_Next(types, 1, &found, &given));
		note(" %d", (int)given);
		if (given == 1)
			free_type(found);
		IEnumMediaTypes_Release(types);
	}
	note("\n");
	for (int at = 0; at < 40; ++at) {
		AM_MEDIA_TYPE *const type = type_at(pin, at);
		if (!type)
			break;
		note(" %s %d:", name, at);
		tell_type(type);
		free_type(type);
	}
}

/* ---- the filter as it is made ---- */

static const struct {
	const char *name;
	const GUID *id;
} faces[] = {
	{"base", &IID_IBaseFilter}, {"bag", &IID_IPersistPropertyBag}, {"stream", &IID_IPersistStream}, {"flags", &IID_IAMFilterMiscFlags},
	{"seeking", &IID_IMediaSeeking}, {"position", &IID_IMediaPosition}, {"quality", &IID_IQualityControl}, {"memory", &IID_IMemInputPin},
	{"pin", &IID_IPin}, {"reader", &IID_IAsyncReader}, {"properties", &IID_IKsPropertySet}, {"pages", &IID_ISpecifyPropertyPages},
	{"config", &IID_IAMStreamConfig}, {"compression", &IID_IAMVideoCompression}, {"dialogs", &IID_IAMVfwCompressDialogs}, {"dispatch", &IID_IDispatch}
};

static void tell_faces(IUnknown *object, const char *name)
{
	note(" %s has", name);
	for (int at = 0; at < ARRAYSIZE(faces); ++at) {
		IUnknown *found = NULL;
		if (SUCCEEDED(IUnknown_QueryInterface(object, faces[at].id, (void **)&found)) && found) {
			note(" %s", faces[at].name);
			IUnknown_Release(found);
		}
	}
	note("\n");
}

static IPin *pin_at(IBaseFilter *filter, int index)
{
	IEnumPins *pins;
	IPin *pin = NULL;
	if (FAILED(IBaseFilter_EnumPins(filter, &pins)))
		return NULL;
	if (index)
		IEnumPins_Skip(pins, index);
	if (IEnumPins_Next(pins, 1, &pin, NULL) != S_OK)
		pin = NULL;
	IEnumPins_Release(pins);
	return pin;
}

static void tell_pin(IPin *pin)
{
	PIN_INFO info;
	WCHAR *id = NULL;
	PIN_DIRECTION direction = 9;
	IPin *peer = (void *)7;
	AM_MEDIA_TYPE type;
	ULONG count = 7;
	HRESULT status = IPin_QueryPinInfo(pin, &info);
	note(" pin %x %d \"%S\"", (UINT)status, info.dir, info.achName);
	if (info.pFilter)
		IBaseFilter_Release(info.pFilter);
	status = IPin_QueryId(pin, &id);
	note(" id %x \"%S\"", (UINT)status, id ? id : L"");
	CoTaskMemFree(id);
	IPin_QueryDirection(pin, &direction);
	note(" way %d", direction);
	status = IPin_ConnectedTo(pin, &peer);
	note(" peer %x %d", (UINT)status, peer == NULL);
	note(" type %x", (UINT)IPin_ConnectionMediaType(pin, &type));
	note(" leave %x", (UINT)IPin_Disconnect(pin));
	note(" inside %x", (UINT)IPin_QueryInternalConnections(pin, NULL, &count));
	note(" %d\n", (int)count);
	tell_faces((IUnknown *)pin, "it");
}

static void tell_state(IBaseFilter *filter)
{
	FILTER_STATE state = 9;
	HRESULT status = IBaseFilter_GetState(filter, 0, &state);
	note(" state %x %d", (UINT)status, state);
	status = IBaseFilter_Pause(filter);
	note(" pause %x", (UINT)status);
	status = IBaseFilter_GetState(filter, 0, &state);
	note(" %x %d", (UINT)status, state);
	status = IBaseFilter_Run(filter, 0);
	note(" run %x", (UINT)status);
	status = IBaseFilter_GetState(filter, 0, &state);
	note(" %x %d", (UINT)status, state);
	status = IBaseFilter_Stop(filter);
	note(" stop %x", (UINT)status);
	status = IBaseFilter_GetState(filter, 0, &state);
	note(" %x %d\n", (UINT)status, state);
}

static const WCHAR *const pin_names[] = {L"In", L"Out", L"input pin", L"output pin", L"XForm In", L"XForm Out", L"Input", L"Output"};

static IBaseFilter *make(const char *name, const GUID *id)
{
	IBaseFilter *filter = NULL;
	const HRESULT status = CoCreateInstance(id, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&filter);
	if (FAILED(status))
		note("%s: %x\n", name, (UINT)status);
	return filter;
}

static void look(const char *name, const GUID *id)
{
	IBaseFilter *const filter = make(name, id);
	FILTER_INFO info;
	WCHAR *vendor = NULL;
	CLSID class;
	if (!filter)
		return;
	HRESULT status = IBaseFilter_QueryFilterInfo(filter, &info);
	note("%s: info %x \"%S\"", name, (UINT)status, info.achName);
	status = IBaseFilter_GetClassID(filter, &class);
	note(" class %x", (UINT)status);
	note(" %d", IsEqualGUID(&class, id));
	note(" vendor %x\n", (UINT)IBaseFilter_QueryVendorInfo(filter, &vendor));
	tell_faces((IUnknown *)filter, "it");
	for (int at = 0; at < 4; ++at) {
		IPin *const pin = pin_at(filter, at);
		if (!pin)
			break;
		tell_pin(pin);
		tell_types(pin, "own");
		IPin_Release(pin);
	}
	for (int at = 0; at < ARRAYSIZE(pin_names); ++at) {
		IPin *pin = NULL;
		note(" %x", (UINT)IBaseFilter_FindPin(filter, pin_names[at], &pin));
		if (pin)
			IPin_Release(pin);
	}
	note("\n");
	tell_state(filter);
	note(" left %d\n", (int)IBaseFilter_Release(filter));
}

/* ---- a stream ---- */

static BYTE input_bytes[4096];

static void hand_in(IMemInputPin *memory, IMemAllocator *allocator, LONG size, REFERENCE_TIME start, REFERENCE_TIME stop, BOOL key)
{
	IMediaSample *sample = NULL;
	BYTE *bytes;
	HRESULT status = IMemAllocator_GetBuffer(allocator, &sample, NULL, NULL, 0);
	if (FAILED(status)) {
		note("  no buffer %x\n", (UINT)status);
		return;
	}
	IMediaSample_GetPointer(sample, &bytes);
	CopyMemory(bytes, input_bytes, size);
	IMediaSample_SetActualDataLength(sample, size);
	IMediaSample_SetTime(sample, start >= 0 ? &start : NULL, stop >= 0 ? &stop : NULL);
	IMediaSample_SetSyncPoint(sample, key);
	status = IMemInputPin_Receive(memory, sample);
	note("  sent %x", (UINT)status);
	IMediaSample_Release(sample);
	note("\n");
}

/* Sends samples through the filter, whose input is joined, to a pin that takes one of the types it offers. */
static void stream(IBaseFilter *filter, IPin *in, IPin *out, const AM_MEDIA_TYPE *wanted, LONG size)
{
	IMemInputPin *memory = NULL;
	IMemAllocator *allocator = NULL;
	ALLOCATOR_PROPERTIES asked = {1, 4096, 1, 0}, actual = {0};
	LONGLONG first = 100, last = 200;
	sink_type = *wanted;
	note(" stream");
	HRESULT status = IPin_Connect(out, &sink, wanted);
	note("  joined %x\n", (UINT)status);
	if (FAILED(status))
		return;
	IPin_QueryInterface(in, &IID_IMemInputPin, (void **)&memory);
	status = IMemInputPin_GetAllocatorRequirements(memory, &actual);
	note("  asks %x", (UINT)status);
	status = IMemInputPin_GetAllocator(memory, &allocator);
	note(" gives %x", (UINT)status);
	status = IMemAllocator_SetProperties(allocator, &asked, &actual);
	note(" room %x %d %d", (UINT)status, (int)actual.cBuffers, (int)actual.cbBuffer);
	note(" told %x", (UINT)IMemInputPin_NotifyAllocator(memory, allocator, FALSE));
	note(" blocks %x\n", (UINT)IMemInputPin_ReceiveCanBlock(memory));
	IMediaSample *sample = NULL;
	IMemAllocator_Commit(allocator);
	IMemAllocator_GetBuffer(allocator, &sample, NULL, NULL, 0);
	IMediaSample_SetActualDataLength(sample, size);
	note("  stopped %x\n", (UINT)IMemInputPin_Receive(memory, sample));
	status = IBaseFilter_Pause(filter);
	note("  pause %x\n", (UINT)status);
	status = IBaseFilter_Run(filter, 0);
	note("  run %x\n", (UINT)status);
	status = IPin_NewSegment(in, 0, 10000000, 1.0);
	note("  segment %x\n", (UINT)status);
	IMediaSample_Release(sample);
	hand_in(memory, allocator, size, 0, 400000, TRUE);
	hand_in(memory, allocator, size, 400000, 800000, FALSE);
	hand_in(memory, allocator, size, 900000, -1, TRUE);
	hand_in(memory, allocator, size, -1, -1, TRUE);
	if (SUCCEEDED(IMemAllocator_GetBuffer(allocator, &sample, NULL, NULL, 0))) {
		BYTE *bytes;
		REFERENCE_TIME start = 2000000, stop = 3000000;
		IMediaSample_GetPointer(sample, &bytes);
		CopyMemory(bytes, input_bytes, size);
		IMediaSample_SetActualDataLength(sample, size);
		IMediaSample_SetTime(sample, &start, &stop);
		IMediaSample_SetMediaTime(sample, &first, &last);
		IMediaSample_SetPreroll(sample, TRUE);
		IMediaSample_SetDiscontinuity(sample, TRUE);
		IMediaSample_SetSyncPoint(sample, TRUE);
		status = IMemInputPin_Receive(memory, sample);
		note("  marked %x\n", (UINT)status);
		IMediaSample_SetActualDataLength(sample, 0);
		status = IMemInputPin_Receive(memory, sample);
		note("  empty %x\n", (UINT)status);
		IMediaSample_Release(sample);
	}
	status = IPin_EndOfStream(in);
	note("  end %x", (UINT)status);
	status = IPin_BeginFlush(in);
	note(" flush %x", (UINT)status);
	status = IPin_EndFlush(in);
	note(" %x", (UINT)status);
	status = IBaseFilter_Stop(filter);
	note(" stop %x\n", (UINT)status);
	IMemAllocator_Decommit(allocator);
	IMemAllocator_Release(allocator);
	IMemInputPin_Release(memory);
	IPin_Disconnect(out);
}

/* Joins the input with a type, tells what is offered then, and streams with a few of the offers. */
static void convert(const char *name, const GUID *id, const AM_MEDIA_TYPE *type, LONG size, int streams)
{
	IBaseFilter *const filter = make(name, id);
	if (!filter)
		return;
	IFilterGraph *graph = NULL;
	CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IFilterGraph, (void **)&graph);
	IFilterGraph_AddFilter(graph, filter, L"filter");
	IPin *const in = pin_at(filter, 0), *const out = pin_at(filter, 1);
	given_type = type;
	note("%s", name);
	note(": accepts %x", (UINT)IPin_QueryAccept(in, type));
	const HRESULT status = IPin_ReceiveConnection(in, &source, type);
	note(" joins %x\n", (UINT)status);
	int count = 0;
	if (SUCCEEDED(status)) {
		tell_types(in, "in");
		tell_types(out, "out");
		note(" own back %x\n", (UINT)IPin_QueryAccept(out, type));
		for (AM_MEDIA_TYPE *offer; (offer = type_at(out, count)); ++count) {
			note(" %x", (UINT)IPin_QueryAccept(out, offer));
			free_type(offer);
		}
		note("\n");
		for (int at = 0; at < min(count, streams); ++at) {
			AM_MEDIA_TYPE *const offer = type_at(out, at);
			stream(filter, in, out, offer, size);
			free_type(offer);
		}
	}
	IPin_Disconnect(in);
	IPin_Release(in);
	IPin_Release(out);
	IFilterGraph_Release(graph);
	note(" left %d\n", (int)IBaseFilter_Release(filter));
}

/* ---- the streams ---- */

static AM_MEDIA_TYPE sound_type(const GUID *kind, WAVEFORMATEX *wave, int size)
{
	return (AM_MEDIA_TYPE){MEDIATYPE_Audio, *kind, TRUE, FALSE, wave->nBlockAlign, FORMAT_WaveFormatEx, NULL, size, (BYTE *)wave};
}

static void sounds(void)
{
	WAVEFORMATEX plain = {WAVE_FORMAT_PCM, 1, 8000, 16000, 2, 16, 0}, law = {WAVE_FORMAT_MULAW, 1, 8000, 8000, 1, 8, 0}, stereo = {WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0},
		odd = {0x7777, 1, 8000, 8000, 1, 8, 0};
	IMAADPCMWAVEFORMAT packed = {{WAVE_FORMAT_IMA_ADPCM, 1, 8000, 4055, 256, 4, 2}, 505};
	const GUID law_kind = {WAVE_FORMAT_MULAW, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}}, packed_kind = {WAVE_FORMAT_IMA_ADPCM, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}},
		odd_kind = {0x7777, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
	for (int at = 0; at < 4096; ++at)
		input_bytes[at] = (BYTE)(at * 7 + at / 64);
	AM_MEDIA_TYPE type = sound_type(&law_kind, &law, sizeof law);
	convert("mu-law", &class_sound, &type, 320, 3);
	type.subtype = GUID_NULL;
	convert("mu-law without a kind", &class_sound, &type, 320, 0);
	type = sound_type(&MEDIASUBTYPE_PCM, &plain, sizeof plain);
	convert("plain", &class_sound, &type, 320, 2);
	type = sound_type(&MEDIASUBTYPE_PCM, &stereo, sizeof stereo);
	convert("plain stereo", &class_sound, &type, 1764, 1);
	for (int at = 0; at < 1024; ++at)
		input_bytes[at] = at % 256 < 4 ? 0 : (BYTE)(at * 5);
	type = sound_type(&packed_kind, &packed.wfx, sizeof packed);
	convert("packed", &class_sound, &type, 512, 1);
	type = sound_type(&odd_kind, &odd, sizeof odd);
	convert("odd", &class_sound, &type, 320, 1);
	type.majortype = MEDIATYPE_Video;
	convert("not sound", &class_sound, &type, 320, 1);
}

/* ---- the format the sound converter is told to give ---- */

/* A bag that names what is asked of it and has a codec's number. */
static HRESULT WINAPI bag_query(IPropertyBag *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IPropertyBag) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI bag_count(IPropertyBag *self) { return (void)self, 2; }

static HRESULT WINAPI bag_read(IPropertyBag *self, LPCOLESTR name, VARIANT *value, IErrorLog *log)
{
	(void)self, (void)log;
	note(" reads \"%S", name);
	note("\" as %d", V_VT(value));
	V_VT(value) = VT_I4;
	V_I4(value) = WAVE_FORMAT_MULAW;
	return S_OK;
}

static HRESULT WINAPI bag_write(IPropertyBag *self, LPCOLESTR name, VARIANT *value) { return (void)self, note(" writes \"%S\" %d %d", name, V_VT(value), (int)V_I4(value)), S_OK; }
static IPropertyBagVtbl bag_table = {bag_query, bag_count, bag_count, bag_read, bag_write};
static IPropertyBag bag = {&bag_table};

static void tell_config(IAMStreamConfig *config)
{
	AM_MEDIA_TYPE *type = NULL;
	int count = 7, size = 7;
	HRESULT status = IAMStreamConfig_GetFormat(config, &type);
	note(" format %x", (UINT)status);
	if (SUCCEEDED(status) && type) {
		tell_type(type);
		free_type(type);
	} else
		note("\n");
	status = IAMStreamConfig_GetNumberOfCapabilities(config, &count, &size);
	note(" count %x %d %d\n", (UINT)status, count, size);
	const int asked[] = {0, 1, 5, 200, -1};
	for (int at = 0; at < ARRAYSIZE(asked); ++at) {
		AUDIO_STREAM_CONFIG_CAPS caps;
		FillMemory(&caps, sizeof caps, 0);
		type = NULL;
		status = IAMStreamConfig_GetStreamCaps(config, asked[at], &type, (BYTE *)&caps);
		note(" caps %d %x", asked[at], (UINT)status);
		note(" %08x %d %d %d", (UINT)caps.guid.Data1, (int)caps.MinimumChannels, (int)caps.MaximumChannels, (int)caps.ChannelsGranularity);
		note(" %d %d %d", (int)caps.MinimumBitsPerSample, (int)caps.MaximumBitsPerSample, (int)caps.BitsPerSampleGranularity);
		note(" %d %d %d", (int)caps.MinimumSampleFrequency, (int)caps.MaximumSampleFrequency, (int)caps.SampleFrequencyGranularity);
		if (status == S_OK && type) {
			tell_type(type);
			free_type(type);
		} else
			note("\n");
	}
}

static void tell_saved(IBaseFilter *filter)
{
	IPersistStream *saved = NULL;
	IPersistPropertyBag *kept = NULL;
	IStream *stream = NULL;
	ULARGE_INTEGER size;
	STATSTG state;
	HGLOBAL memory;
	size.QuadPart = 0xeeee;
	IBaseFilter_QueryInterface(filter, &IID_IPersistStream, (void **)&saved);
	IBaseFilter_QueryInterface(filter, &IID_IPersistPropertyBag, (void **)&kept);
	if (!saved || !kept) {
		note(" nothing saved\n");
		return;
	}
	HRESULT status = IPersistStream_GetSizeMax(saved, &size);
	note(" most %x %d", (UINT)status, (int)size.QuadPart);
	note(" changed %x", (UINT)IPersistStream_IsDirty(saved));
	CreateStreamOnHGlobal(NULL, TRUE, &stream);
	status = IPersistStream_Save(saved, stream, TRUE);
	note(" save %x", (UINT)status);
	IStream_Stat(stream, &state, STATFLAG_NONAME);
	GetHGlobalFromStream(stream, &memory);
	const DWORD length = state.cbSize.LowPart;
	const BYTE *const bytes = GlobalLock(memory);
	note(" %d:", (int)length);
	for (DWORD at = 0; at < length && at < 160; ++at)
		note("%02x", bytes[at]);
	GlobalUnlock(memory);
	note(" changed %x\n", (UINT)IPersistStream_IsDirty(saved));
	LARGE_INTEGER zero = {0};
	IStream_Seek(stream, zero, STREAM_SEEK_SET, NULL);
	note(" load %x\n", (UINT)IPersistStream_Load(saved, stream));
	IStream_Release(stream);
	note(" bag new %x\n", (UINT)IPersistPropertyBag_InitNew(kept));
	note(" bag save");
	status = IPersistPropertyBag_Save(kept, &bag, TRUE, TRUE);
	note(" %x\n", (UINT)status);
	IPersistStream_Release(saved);
	IPersistPropertyBag_Release(kept);
}

static void told_format(void)
{
	static const struct {
		const char *name;
		WAVEFORMATEX wave;
	} wanted[] = {{"rate", {WAVE_FORMAT_PCM, 1, 11025, 22050, 2, 16, 0}}, {"packed", {WAVE_FORMAT_ALAW, 1, 8000, 8000, 1, 8, 0}}, {"plain", {WAVE_FORMAT_PCM, 1, 8000, 16000, 2, 16, 0}}};
	WAVEFORMATEX law = {WAVE_FORMAT_MULAW, 1, 8000, 8000, 1, 8, 0};
	const GUID law_kind = {WAVE_FORMAT_MULAW, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
	AM_MEDIA_TYPE type = sound_type(&law_kind, &law, sizeof law);
	IAMStreamConfig *config = NULL;
	IBaseFilter *const filter = make("told", &class_sound);
	if (!filter)
		return;
	IFilterGraph *graph = NULL;
	CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IFilterGraph, (void **)&graph);
	IFilterGraph_AddFilter(graph, filter, L"filter");
	IPin *const in = pin_at(filter, 0), *const out = pin_at(filter, 1);
	note("told\n");
	tell_saved(filter);
	IPin_QueryInterface(out, &IID_IAMStreamConfig, (void **)&config);
	if (config) {
		tell_config(config);
		note(" none %x\n", (UINT)IAMStreamConfig_SetFormat(config, NULL));
		note(" early %x\n", (UINT)IAMStreamConfig_SetFormat(config, &type));
		given_type = &type;
		note(" joins %x\n", (UINT)IPin_ReceiveConnection(in, &source, &type));
		tell_config(config);
		for (int at = 0; at < ARRAYSIZE(wanted); ++at) {
			WAVEFORMATEX wave = wanted[at].wave;
			AM_MEDIA_TYPE one = sound_type(&MEDIASUBTYPE_PCM, &wave, sizeof wave);
			one.subtype.Data1 = wave.wFormatTag;
			note(" set %s", wanted[at].name);
			note(" %x", (UINT)IAMStreamConfig_SetFormat(config, &one));
			note("\n");
			tell_types(out, "out");
			AM_MEDIA_TYPE *now = NULL;
			const HRESULT status = IAMStreamConfig_GetFormat(config, &now);
			note(" now %x", (UINT)status);
			if (SUCCEEDED(status) && now) {
				tell_type(now);
				free_type(now);
			} else
				note("\n");
		}
		tell_saved(filter);
		note(" back %x\n", (UINT)IAMStreamConfig_SetFormat(config, NULL));
		tell_types(out, "out");
		IPin_Disconnect(in);
		IAMStreamConfig_Release(config);
	}
	IPersistPropertyBag *kept = NULL;
	IBaseFilter_QueryInterface(filter, &IID_IPersistPropertyBag, (void **)&kept);
	if (kept) {
		note(" bag load");
		note(" %x\n", (UINT)IPersistPropertyBag_Load(kept, &bag, NULL));
		IPersistPropertyBag_Release(kept);
		tell_types(out, "out");
		WAVEFORMATEX plain = {WAVE_FORMAT_PCM, 1, 8000, 16000, 2, 16, 0};
		AM_MEDIA_TYPE from = sound_type(&MEDIASUBTYPE_PCM, &plain, sizeof plain);
		given_type = &from;
		note(" joins %x\n", (UINT)IPin_ReceiveConnection(in, &source, &from));
		tell_types(out, "out");
		tell_saved(filter);
		IPin_Disconnect(in);
	}
	IPin_Release(in);
	IPin_Release(out);
	IFilterGraph_Release(graph);
	note(" left %d\n", (int)IBaseFilter_Release(filter));
}

typedef struct {
	VIDEOINFOHEADER video;
	DWORD rest[256];
} picture_format;

static AM_MEDIA_TYPE picture_type(const GUID *kind, picture_format *format, int width, int height, int bits, DWORD compression, int rest)
{
	ZeroMemory(format, sizeof *format);
	format->video.AvgTimePerFrame = 400000;
	format->video.bmiHeader = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), width, height, 1, (WORD)bits, compression, 0, 0, 0, 0, 0};
	const int line = (width * bits + 31) / 32 * 4;
	format->video.bmiHeader.biSizeImage = line * (height < 0 ? -height : height);
	return (AM_MEDIA_TYPE){MEDIATYPE_Video, *kind, TRUE, FALSE, format->video.bmiHeader.biSizeImage, FORMAT_VideoInfo, NULL, sizeof(VIDEOINFOHEADER) + rest * 4, (BYTE *)format};
}

static void pictures(void)
{
	picture_format format;
	/* Four blocks of 4x4 pixels, each of one colour. */
	static const WORD blocks[] = {0xfc00, 0x83e0, 0x801f, 0xffff, 0x0000};
	CopyMemory(input_bytes, blocks, sizeof blocks);
	AM_MEDIA_TYPE type = picture_type(&kind_cram, &format, 8, 8, 16, mmioFOURCC('C', 'R', 'A', 'M'), 0);
	convert("cram", &class_pictures, &type, sizeof blocks, 9);
	SetRect(&format.video.rcSource, 0, 0, 8, 8);
	format.video.rcTarget = format.video.rcSource;
	convert("cram with places", &class_pictures, &type, sizeof blocks, 0);
	type = picture_type(&kind_none, &format, 8, 8, 24, mmioFOURCC('1', '1', '1', '1'), 0);
	convert("unknown", &class_pictures, &type, 100, 1);
	for (int at = 0; at < 4096; ++at)
		input_bytes[at] = (BYTE)(at * 13 + 16);
	type = picture_type(&MEDIASUBTYPE_YUY2, &format, 8, 4, 16, mmioFOURCC('Y', 'U', 'Y', '2'), 0);
	convert("yuy2", &class_pictures, &type, 64, 2);
	type = picture_type(&MEDIASUBTYPE_RGB24, &format, 8, 4, 24, BI_RGB, 0);
	convert("rgb24", &class_pictures, &type, 96, 1);
}

/* Only what is offered: Windows' own converter stops this program as its graph pauses. */
static void colours(void)
{
	static const struct {
		const char *name;
		const GUID *kind;
		int bits, height;
		DWORD compression, rest;
	} kinds[] = {
		{"rgb32", &MEDIASUBTYPE_RGB32, 32, 4, BI_RGB, 0}, {"rgb24", &MEDIASUBTYPE_RGB24, 24, 4, BI_RGB, 0}, {"rgb565", &MEDIASUBTYPE_RGB565, 16, 4, BI_BITFIELDS, 3},
		{"rgb555", &MEDIASUBTYPE_RGB555, 16, 4, BI_RGB, 0}, {"rgb8", &MEDIASUBTYPE_RGB8, 8, 4, BI_RGB, 256}, {"rgb4", &MEDIASUBTYPE_RGB4, 4, 4, BI_RGB, 16},
		{"rgb1", &MEDIASUBTYPE_RGB1, 1, 4, BI_RGB, 2}, {"argb32", &MEDIASUBTYPE_ARGB32, 32, 4, BI_RGB, 0}, {"rgb24 down", &MEDIASUBTYPE_RGB24, 24, -4, BI_RGB, 0},
		{"yuy2", &MEDIASUBTYPE_YUY2, 16, 4, 0x32595559, 0}
	};
	picture_format format;
	for (int at = 0; at < 4096; ++at)
		input_bytes[at] = (BYTE)(at * 13 + 16);
	for (int kind = 0; kind < ARRAYSIZE(kinds); ++kind) {
		AM_MEDIA_TYPE type = picture_type(kinds[kind].kind, &format, 6, kinds[kind].height, kinds[kind].bits, kinds[kind].compression, kinds[kind].rest);
		if (kinds[kind].rest == 3) {
			format.rest[0] = 0xf800;
			format.rest[1] = 0x7e0;
			format.rest[2] = 0x1f;
		} else
			for (DWORD at = 0; at < kinds[kind].rest; ++at)
				format.rest[at] = at * 0x10203;
		convert(kinds[kind].name, &class_colours, &type, format.video.bmiHeader.biSizeImage, 0);
	}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	CoCreateInstance(&CLSID_InfTee, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&neighbour);
	look("sound", &class_sound);
	look("pictures", &class_pictures);
	look("colours", &class_colours);
	sounds();
	told_format();
	pictures();
	colours();
	IBaseFilter_Release(neighbour);
	CoUninitialize();
	measured_end();
}
