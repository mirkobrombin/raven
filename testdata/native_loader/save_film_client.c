/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The filters of qcap.dll and its builder of graphs: a film made here is written again to another file, and shown twice at once. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <dshow.h>
#include <vfw.h>
#include "made_film.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "save_film_answers.inc"
#endif

DEFINE_GUID(nothing_renderer, 0xc1f400a4, 0x3f08, 0x11d3, 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37);

/* From a library beside this program when there is one, and else the class that is registered. */
static HRESULT make(REFCLSID id, REFIID iid, void *out)
{
	static HRESULT (WINAPI *give)(REFCLSID, REFIID, void **);
	static BOOL asked;
	IClassFactory *factory;
	*(void **)out = NULL;
	if (!asked) {
		asked = TRUE;
		if (GetFileAttributesW(L"qcap.dll") != INVALID_FILE_ATTRIBUTES)
			give = (void *)GetProcAddress(LoadLibraryW(L".\\qcap.dll"), "DllGetClassObject");
	}
	if (!give || FAILED(give(id, &IID_IClassFactory, (void **)&factory)))
		return CoCreateInstance(id, NULL, CLSCTX_INPROC_SERVER, iid, out);
	const HRESULT status = IClassFactory_CreateInstance(factory, NULL, iid, out);
	IClassFactory_Release(factory);
	return status;
}

static const char *kind_of(const GUID *id)
{
	static const struct { const GUID *id; const char *name; } known[] = {{&GUID_NULL, "null"}, {&MEDIATYPE_Stream, "stream"}, {&MEDIASUBTYPE_Avi, "avi"}, {&MEDIATYPE_Video, "video"}, {&MEDIATYPE_Audio, "audio"},
		{&FORMAT_None, "none"}, {&MEDIASUBTYPE_RGB24, "rgb24"}, {&FORMAT_VideoInfo, "videoinfo"}};
	for (int at = 0; at < (int)ARRAYSIZE(known); ++at)
		if (IsEqualGUID(known[at].id, id))
			return known[at].name;
	return "other";
}

static void show_pins(const char *what, IBaseFilter *filter)
{
	IEnumPins *pins = NULL;
	IPin *pin;
	note("%s:", what);
	if (FAILED(IBaseFilter_EnumPins(filter, &pins))) {
		note(" no pins\n");
		return;
	}
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_INFO about = {0};
		WCHAR *id = NULL;
		IPin *peer = NULL;
		IEnumMediaTypes *types = NULL;
		AM_MEDIA_TYPE *type;
		IPin_QueryPinInfo(pin, &about);
		if (about.pFilter)
			IBaseFilter_Release(about.pFilter);
		IPin_QueryId(pin, &id);
		note(" [%S|%S %d", about.achName, id, about.dir);
		CoTaskMemFree(id);
		const HRESULT joined = IPin_ConnectedTo(pin, &peer);
		note(" %x", (int)joined);
		if (peer)
			IPin_Release(peer);
		else if (SUCCEEDED(IPin_EnumMediaTypes(pin, &types))) {
			while (IEnumMediaTypes_Next(types, 1, &type, NULL) == S_OK) {
				note(" %s", kind_of(&type->majortype));
				note("/%s", kind_of(&type->subtype));
				note("/%s", kind_of(&type->formattype));
				CoTaskMemFree(type->pbFormat);
				CoTaskMemFree(type);
			}
			IEnumMediaTypes_Release(types);
		}
		note("]");
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	note("\n");
}

/* ---- what each filter says of itself ---- */

static void writer(void)
{
	IBaseFilter *filter;
	IFileSinkFilter *sink = NULL;
	IFileSinkFilter2 *second = NULL;
	IAMFilterMiscFlags *flags = NULL;
	WCHAR *name = NULL;
	AM_MEDIA_TYPE type = {{0}};
	DWORD mode = 9;
	note("writer %x", (int)make(&CLSID_FileWriter, &IID_IBaseFilter, &filter));
	if (!filter)
		return;
	note(" %x", (int)IBaseFilter_QueryInterface(filter, &IID_IFileSinkFilter, (void **)&sink));
	note(" %x", (int)IBaseFilter_QueryInterface(filter, &IID_IFileSinkFilter2, (void **)&second));
	note(" %x", (int)IBaseFilter_QueryInterface(filter, &IID_IAMFilterMiscFlags, (void **)&flags));
	note(" flags %x\n", flags ? (int)IAMFilterMiscFlags_GetMiscFlags(flags) : -1);
	show_pins("writer", filter);
	note("name %x", (int)IFileSinkFilter_GetCurFile(sink, &name, &type));
	note(" %d", name != NULL);
	note(" none %x", (int)IFileSinkFilter_SetFileName(sink, NULL, NULL));
	note(" set %x", (int)IFileSinkFilter_SetFileName(sink, L"written.bin", NULL));
	note(" get %x", (int)IFileSinkFilter_GetCurFile(sink, &name, &type));
	note(" [%S] %s", name, kind_of(&type.majortype));
	note("/%s\n", kind_of(&type.subtype));
	CoTaskMemFree(name);
	if (second) {
		note("mode %x", (int)IFileSinkFilter2_GetMode(second, &mode));
		note(" %d", (int)mode);
		note(" one %x", (int)IFileSinkFilter2_SetMode(second, AM_FILE_OVERWRITE));
		note(" two %x", (int)IFileSinkFilter2_SetMode(second, 2));
		IFileSinkFilter2_GetMode(second, &mode);
		note(" now %d there %d\n", (int)mode, GetFileAttributesW(L"written.bin") != INVALID_FILE_ATTRIBUTES);
		IFileSinkFilter2_Release(second);
	}
	if (flags)
		IAMFilterMiscFlags_Release(flags);
	show_pins("named", filter);
	IFileSinkFilter_Release(sink);
	note("left %d\n", (int)IBaseFilter_Release(filter));
}

static void mixer(void)
{
	IBaseFilter *filter;
	IConfigAviMux *config = NULL;
	IConfigInterleaving *interleaving = NULL;
	IMediaSeeking *seeking = NULL;
	note("mixer %x", (int)make(&CLSID_AviDest, &IID_IBaseFilter, &filter));
	if (!filter)
		return;
	note(" %x", (int)IBaseFilter_QueryInterface(filter, &IID_IConfigAviMux, (void **)&config));
	note(" %x", (int)IBaseFilter_QueryInterface(filter, &IID_IConfigInterleaving, (void **)&interleaving));
	note(" %x\n", (int)IBaseFilter_QueryInterface(filter, &IID_IMediaSeeking, (void **)&seeking));
	show_pins("mixer", filter);
	LONG master = 9;
	BOOL old = 9;
	note("config %x", (int)IConfigAviMux_GetMasterStream(config, &master));
	note(" %d", (int)master);
	note(" %x", (int)IConfigAviMux_GetOutputCompatibilityIndex(config, &old));
	note(" %d", old);
	for (int at = -2; at < 3; ++at)
		note(" %x", (int)IConfigAviMux_SetMasterStream(config, at));
	InterleavingMode mode = 9;
	REFERENCE_TIME every = 1, before = 1, bad = -1;
	note("\ninterleaving %x", (int)IConfigInterleaving_get_Mode(interleaving, &mode));
	note(" %d", mode);
	note(" %x", (int)IConfigInterleaving_get_Interleaving(interleaving, &every, &before));
	note(" %d %d", (int)every, (int)before);
	for (int at = 0; at < 5; ++at)
		note(" %x", (int)IConfigInterleaving_put_Mode(interleaving, at));
	note(" bad %x %x\n", (int)IConfigInterleaving_put_Interleaving(interleaving, &bad, NULL), (int)IConfigInterleaving_put_Interleaving(interleaving, NULL, &bad));
	IConfigAviMux_Release(config);
	IConfigInterleaving_Release(interleaving);
	if (seeking)
		IMediaSeeking_Release(seeking);
	note("left %d\n", (int)IBaseFilter_Release(filter));
}

/* ---- a film written again ---- */

static int run(IGraphBuilder *graph, HRESULT *end)
{
	IMediaControl *control;
	IMediaEvent *events;
	LONG code = 0;
	IGraphBuilder_QueryInterface(graph, &IID_IMediaControl, (void **)&control);
	IGraphBuilder_QueryInterface(graph, &IID_IMediaEvent, (void **)&events);
	const HRESULT status = IMediaControl_Run(control);
	*end = IMediaEvent_WaitForCompletion(events, 20000, &code);
	IMediaControl_Stop(control);
	IMediaControl_Release(control);
	IMediaEvent_Release(events);
	return FAILED(status) ? (int)status : (int)code;
}

static void show_film(const WCHAR *path)
{
	static BYTE picture[64 * 48 * 3];
	IAVIFile *file;
	IAVIStream *stream;
	AVIFILEINFOW about;
	AVISTREAMINFOW info;
	BITMAPINFOHEADER format = {0};
	LONG size = sizeof format, read = 0, samples = 0;
	const HRESULT status = AVIFileOpenW(&file, path, OF_READ, NULL);
	note("read %x", (int)status);
	if (status)
		return;
	memset(&about, 0, sizeof about);
	AVIFileInfoW(file, &about, sizeof about);
	note(" streams %d %dx%d frames %d", (int)about.dwStreams, (int)about.dwWidth, (int)about.dwHeight, (int)about.dwLength);
	if (AVIFileGetStream(file, &stream, streamtypeVIDEO, 0)) {
		note(" none\n");
		return;
	}
	AVIStreamInfoW(stream, &info, sizeof info);
	note(" start %d length %d", (int)info.dwStart, (int)info.dwLength);
	note(" speed %d", (int)((ULONGLONG)info.dwRate * 1000 / max(info.dwScale, 1)));
	note(" handler %x size %d", (int)info.fccHandler, (int)info.dwSampleSize);
	AVIStreamReadFormat(stream, 0, &format, &size);
	note(" format %d %dx%d %d\n", (int)size, (int)format.biWidth, (int)format.biHeight, format.biBitCount);
	for (int frame = 0; frame < (int)info.dwLength; ++frame) {
		memset(picture, 0, sizeof picture);
		note(" %x", (int)AVIStreamRead(stream, frame, 1, picture, sizeof picture, &read, &samples));
		note(" %d %d:%d.%d", (int)read, picture[0], picture[1], picture[2]);
	}
	note("\n");
	AVIStreamRelease(stream);
	AVIFileRelease(file);
}

static IGraphBuilder *graph_with(ICaptureGraphBuilder2 *builder, const WCHAR *path, IBaseFilter **source)
{
	IGraphBuilder *graph = NULL;
	CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IGraphBuilder, (void **)&graph);
	note("graph %x", (int)ICaptureGraphBuilder2_SetFiltergraph(builder, graph));
	note(" source %x\n", (int)IGraphBuilder_AddSourceFilter(graph, path, L"film", source));
	return graph;
}

static void copy_film(void)
{
	ICaptureGraphBuilder2 *builder;
	ICaptureGraphBuilder *older = NULL;
	IGraphBuilder *graph, *same = NULL;
	IBaseFilter *source = NULL, *mixing = NULL;
	IFileSinkFilter *sink = NULL;
	IConfigAviMux *config = NULL;
	IPin *pin = NULL;
	HRESULT end;
	note("builder %x", (int)make(&CLSID_CaptureGraphBuilder2, &IID_ICaptureGraphBuilder2, &builder));
	if (!builder)
		return;
	note(" older %x", (int)ICaptureGraphBuilder2_QueryInterface(builder, &IID_ICaptureGraphBuilder, (void **)&older));
	if (older)
		ICaptureGraphBuilder_Release(older);
	note(" none %x", (int)ICaptureGraphBuilder2_GetFiltergraph(builder, &same));
	note(" %d", same != NULL);
	note(" null %x\n", (int)ICaptureGraphBuilder2_SetFiltergraph(builder, NULL));
	graph = graph_with(builder, L"film.avi", &source);
	note("again %x", (int)ICaptureGraphBuilder2_SetFiltergraph(builder, graph));
	note(" get %x", (int)ICaptureGraphBuilder2_GetFiltergraph(builder, &same));
	note(" %d\n", same == graph);
	if (same)
		IGraphBuilder_Release(same);
	note("output %x", (int)ICaptureGraphBuilder2_SetOutputFileName(builder, &MEDIASUBTYPE_Avi, L"copy.avi", &mixing, &sink));
	note(" %d %d", mixing != NULL, sink != NULL);
	note(" there %d\n", GetFileAttributesW(L"copy.avi") != INVALID_FILE_ATTRIBUTES);
	if (!mixing)
		return;
	show_pins("before", mixing);
	note("pin %x", (int)ICaptureGraphBuilder2_FindPin(builder, (IUnknown *)source, PINDIR_OUTPUT, NULL, NULL, TRUE, 0, &pin));
	note(" %d", pin != NULL);
	if (pin)
		IPin_Release(pin);
	pin = NULL;
	note(" second %x", (int)ICaptureGraphBuilder2_FindPin(builder, (IUnknown *)source, PINDIR_OUTPUT, NULL, NULL, TRUE, 1, &pin));
	note(" input %x", (int)ICaptureGraphBuilder2_FindPin(builder, (IUnknown *)source, PINDIR_INPUT, NULL, NULL, TRUE, 0, &pin));
	note(" capture %x\n", (int)ICaptureGraphBuilder2_FindPin(builder, (IUnknown *)source, PINDIR_OUTPUT, &PIN_CATEGORY_CAPTURE, NULL, TRUE, 0, &pin));
	note("render %x\n", (int)ICaptureGraphBuilder2_RenderStream(builder, NULL, NULL, (IUnknown *)source, NULL, mixing));
	show_pins("after", mixing);
	note("find %x", (int)ICaptureGraphBuilder2_FindInterface(builder, NULL, NULL, source, &IID_IConfigAviMux, (void **)&config));
	if (config)
		IConfigAviMux_Release(config);
	config = NULL;
	note(" down %x", (int)ICaptureGraphBuilder2_FindInterface(builder, &LOOK_DOWNSTREAM_ONLY, NULL, source, &IID_IConfigAviMux, (void **)&config));
	if (config)
		IConfigAviMux_Release(config);
	config = NULL;
	note(" up %x", (int)ICaptureGraphBuilder2_FindInterface(builder, &LOOK_UPSTREAM_ONLY, NULL, source, &IID_IConfigAviMux, (void **)&config));
	const GUID *const sides[] = {NULL, &LOOK_DOWNSTREAM_ONLY, &LOOK_UPSTREAM_ONLY};
	for (int at = 0; at < 3; ++at) {
		IUnknown *none = NULL;
		note(" nothing %x", (int)ICaptureGraphBuilder2_FindInterface(builder, sides[at], NULL, source, &IID_IMoniker, (void **)&none));
		note(" %x", (int)ICaptureGraphBuilder2_FindInterface(builder, sides[at], NULL, mixing, &IID_IMoniker, (void **)&none));
	}
	note("\nrun %d", run(graph, &end));
	note(" %x\n", (int)end);
	show_film(L"copy.avi");
	if (sink)
		IFileSinkFilter_Release(sink);
	IBaseFilter_Release(mixing);
	IBaseFilter_Release(source);
	ICaptureGraphBuilder2_Release(builder);
	IGraphBuilder_Release(graph);
}

/* ---- a stream for several filters ---- */

static void several(REFCLSID id, const char *name)
{
	ICaptureGraphBuilder2 *builder;
	IBaseFilter *source = NULL, *tee = NULL, *shown[2] = {NULL, NULL};
	HRESULT end;
	make(&CLSID_CaptureGraphBuilder2, &IID_ICaptureGraphBuilder2, &builder);
	IGraphBuilder *const graph = graph_with(builder, L"film.avi", &source);
	note("%s %x\n", name, (int)make(id, &IID_IBaseFilter, &tee));
	if (!tee)
		return;
	IGraphBuilder_AddFilter(graph, tee, L"tee");
	show_pins("alone", tee);
	note("render %x", (int)ICaptureGraphBuilder2_RenderStream(builder, NULL, NULL, (IUnknown *)source, NULL, tee));
	for (int at = 0; at < 2; ++at) {
		CoCreateInstance(&nothing_renderer, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&shown[at]);
		IGraphBuilder_AddFilter(graph, shown[at], at ? L"second" : L"first");
		note(" %x", (int)ICaptureGraphBuilder2_RenderStream(builder, NULL, NULL, (IUnknown *)tee, NULL, shown[at]));
	}
	note("\n");
	show_pins("joined", tee);
	note("run %d", run(graph, &end));
	note(" %x\n", (int)end);
	for (int at = 0; at < 2; ++at)
		IBaseFilter_Release(shown[at]);
	IBaseFilter_Release(tee);
	IBaseFilter_Release(source);
	ICaptureGraphBuilder2_Release(builder);
	IGraphBuilder_Release(graph);
}

static void files(void)
{
	ICaptureGraphBuilder2 *builder;
	WIN32_FILE_ATTRIBUTE_DATA about = {0};
	make(&CLSID_CaptureGraphBuilder2, &IID_ICaptureGraphBuilder2, &builder);
	DeleteFileW(L"room.bin");
	note("room %x", (int)ICaptureGraphBuilder2_AllocCapFile(builder, L"room.bin", 70000));
	GetFileAttributesExW(L"room.bin", GetFileExInfoStandard, &about);
	note(" %d", (int)about.nFileSizeLow);
	note(" copy %x", (int)ICaptureGraphBuilder2_CopyCaptureFile(builder, L"film.avi", L"other.avi", FALSE, NULL));
	note(" none %x", (int)ICaptureGraphBuilder2_CopyCaptureFile(builder, L"nothing.avi", L"other2.avi", FALSE, NULL));
	note(" file %x\n", (int)ICaptureGraphBuilder2_RenderStream(builder, NULL, NULL, NULL, NULL, NULL));
	ICaptureGraphBuilder2_Release(builder);
	static const DWORD rooms[] = {1, 100, 4096, 65536, 70001, 200000, 0};
	for (int at = 0; at < ARRAYSIZE(rooms); ++at) {
		DWORD first[4] = {0}, got = 0;
		DeleteFileW(L"room.bin");
		make(&CLSID_CaptureGraphBuilder2, &IID_ICaptureGraphBuilder2, &builder);
		note("room of %d", (int)rooms[at]);
		note(" %x", (int)ICaptureGraphBuilder2_AllocCapFile(builder, L"room.bin", rooms[at]));
		GetFileAttributesExW(L"room.bin", GetFileExInfoStandard, &about);
		note(" %d", (int)about.nFileSizeLow);
		const HANDLE file = CreateFileW(L"room.bin", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
		ReadFile(file, first, sizeof first, &got, NULL);
		CloseHandle(file);
		note(" %x %x %x %x", (int)first[0], (int)first[1], (int)first[2], (int)first[3]);
		note(" again %x", (int)ICaptureGraphBuilder2_AllocCapFile(builder, L"room.bin", 50));
		GetFileAttributesExW(L"room.bin", GetFileExInfoStandard, &about);
		note(" %d\n", (int)about.nFileSizeLow);
		ICaptureGraphBuilder2_Release(builder);
	}
	IUnknown *first_kind = NULL, *face = NULL;
	note("first kind %x", (int)make(&CLSID_CaptureGraphBuilder, &IID_IUnknown, &first_kind));
	if (first_kind) {
		note(" %x", (int)IUnknown_QueryInterface(first_kind, &IID_ICaptureGraphBuilder, (void **)&face));
		if (face)
			IUnknown_Release(face);
		face = NULL;
		note(" %x\n", (int)IUnknown_QueryInterface(first_kind, &IID_ICaptureGraphBuilder2, (void **)&face));
		if (face)
			IUnknown_Release(face);
		IUnknown_Release(first_kind);
	}
	face = NULL;
	note("cross %x", (int)make(&CLSID_CaptureGraphBuilder2, &IID_ICaptureGraphBuilder, &face));
	if (face)
		IUnknown_Release(face);
	face = NULL;
	note(" %x\n", (int)make(&CLSID_CaptureGraphBuilder, &IID_ICaptureGraphBuilder, &face));
	if (face)
		IUnknown_Release(face);
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	AVIFileInit();
	DeleteFileW(L"copy.avi");
	DeleteFileW(L"written.bin");
	note("film %d\n", make_film(L"film.avi", 64, 48, 10));
	writer();
	mixer();
	copy_film();
	several(&CLSID_InfTee, "tee");
	several(&CLSID_SmartTee, "smart");
	files();
	AVIFileExit();
	CoUninitialize();
	measured_end();
	return 0;
}
