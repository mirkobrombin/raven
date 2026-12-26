/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Objects of DirectShow made as a part of another object: which classes allow it, whom their interfaces answer for, and what stays when the
 * part is let go. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <dshow.h>
#include <qedit.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "joined_objects_answers.inc"
#endif

DEFINE_GUID(own_face, 0x6f1d5a30, 0x4a5b, 0x4a1c, 0x9b, 0x11, 0x2f, 0x7a, 0x55, 0x10, 0x33, 0x01);
DEFINE_GUID(class_acm_wrapper, 0x6a08cf80, 0x0e18, 0x11cf, 0xa2, 0x4d, 0x00, 0x20, 0xaf, 0xd7, 0x97, 0x67);
DEFINE_GUID(class_avi_decompressor, 0xcf49d4e0, 0x1115, 0x11ce, 0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70);
DEFINE_GUID(class_colour_converter, 0x1643e180, 0x90f5, 0x11ce, 0x97, 0xd5, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a);
DEFINE_GUID(class_mpeg_splitter, 0x336475d0, 0x942a, 0x11ce, 0xa8, 0x70, 0x00, 0xaa, 0x00, 0x2f, 0xea, 0xb5);
DEFINE_GUID(class_seeking, 0x060af76c, 0x68dd, 0x11d0, 0x8f, 0xc1, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0x9d);
DEFINE_GUID(class_wave_parser, 0xd51bd5a1, 0x7548, 0x11cf, 0xa5, 0x20, 0x00, 0x80, 0xc7, 0x7e, 0xf5, 0x8a);
DEFINE_GUID(class_smart_tee, 0xcc58e280, 0x8aa1, 0x11d1, 0xb3, 0xf1, 0x00, 0xaa, 0x00, 0x37, 0x61, 0xc5);
DEFINE_GUID(class_video_compressor, 0xd76e2820, 0x1563, 0x11cf, 0xac, 0x98, 0x00, 0xaa, 0x00, 0x4c, 0x0f, 0xa9);
DEFINE_GUID(class_multimedia_stream, 0x49c47ce5, 0x9ba4, 0x11d0, 0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45);
DEFINE_GUID(class_stream_filter, 0x49c47ce0, 0x9ba4, 0x11d0, 0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45);
DEFINE_GUID(class_picture_stream, 0x49c47ce4, 0x9ba4, 0x11d0, 0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45);
DEFINE_GUID(class_sound_stream, 0x8496e040, 0xaf4c, 0x11d0, 0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45);
DEFINE_GUID(class_sound_data, 0xf2468580, 0xaf8a, 0x11d0, 0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45);
DEFINE_GUID(class_file_reader, 0x187463a0, 0x5bb7, 0x11d3, 0xac, 0xbe, 0x00, 0x80, 0xc7, 0x5e, 0x24, 0x6e);
DEFINE_GUID(class_object_wrapper, 0x94297043, 0xbd82, 0x4dfd, 0xb0, 0xde, 0x81, 0x77, 0x73, 0x9c, 0x6d, 0x20);

static LONG references;

static HRESULT WINAPI whole_query(IUnknown *self, REFIID iid, void **out)
{
	const BOOL mine = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &own_face);
	*out = mine ? self : NULL;
	if (mine)
		++references;
	return mine ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI whole_reference(IUnknown *self)
{
	(void)self;
	return ++references;
}

static ULONG WINAPI whole_release(IUnknown *self)
{
	(void)self;
	return --references;
}

static IUnknownVtbl whole_table = {whole_query, whole_reference, whole_release};
static IUnknown whole = {&whole_table};

static ULONG count_of(IUnknown *object)
{
	IUnknown_AddRef(object);
	return IUnknown_Release(object);
}

static const struct {
	const char *name;
	const GUID *id, *face;
} classes[] = {
	{"graph", &CLSID_FilterGraph, &IID_IFilterGraph}, {"graph without thread", &CLSID_FilterGraphNoThread, &IID_IGraphBuilder}, {"reader", &CLSID_AsyncReader, &IID_IBaseFilter},
	{"avi splitter", &CLSID_AviSplitter, &IID_IBaseFilter}, {"mpeg splitter", &class_mpeg_splitter, &IID_IBaseFilter}, {"sound", &CLSID_DSoundRender, &IID_IBaseFilter},
	{"wave out", &CLSID_AudioRender, &IID_IBaseFilter}, {"video", &CLSID_VideoRenderer, &IID_IBaseFilter}, {"default video", &CLSID_VideoRendererDefault, &IID_IBaseFilter},
	{"mixing video", &CLSID_VideoMixingRenderer, &IID_IBaseFilter}, {"mixing video 9", &CLSID_VideoMixingRenderer9, &IID_IBaseFilter}, {"clock", &CLSID_SystemClock, &IID_IReferenceClock},
	{"allocator", &CLSID_MemoryAllocator, &IID_IMemAllocator}, {"mapper", &CLSID_FilterMapper2, &IID_IFilterMapper2}, {"older mapper", &CLSID_FilterMapper, &IID_IFilterMapper},
	{"seeking", &class_seeking, &IID_ISeekingPassThru}, {"sound packs", &class_acm_wrapper, &IID_IBaseFilter}, {"video packs", &class_avi_decompressor, &IID_IBaseFilter},
	{"colours", &class_colour_converter, &IID_IBaseFilter}, {"wave parser", &class_wave_parser, &IID_IBaseFilter}, {"devices", &CLSID_SystemDeviceEnum, &IID_ICreateDevEnum},
	{"capture builder", &CLSID_CaptureGraphBuilder2, &IID_ICaptureGraphBuilder2}, {"tee", &CLSID_InfTee, &IID_IBaseFilter}, {"smart tee", &class_smart_tee, &IID_IBaseFilter},
	{"writer", &CLSID_FileWriter, &IID_IBaseFilter}, {"avi mixer", &CLSID_AviDest, &IID_IBaseFilter}, {"video compressor", &class_video_compressor, &IID_IBaseFilter},
	{"grabber", &CLSID_SampleGrabber, &IID_IBaseFilter}, {"null renderer", &CLSID_NullRenderer, &IID_IBaseFilter}, {"detector", &CLSID_MediaDet, &IID_IMediaDet},
	{"streams", &class_multimedia_stream, &IID_IUnknown}, {"stream filter", &class_stream_filter, &IID_IBaseFilter}, {"picture stream", &class_picture_stream, &IID_IUnknown},
	{"sound stream", &class_sound_stream, &IID_IUnknown}, {"sound data", &class_sound_data, &IID_IUnknown}, {"asf reader", &class_file_reader, &IID_IBaseFilter},
	{"object wrapper", &class_object_wrapper, &IID_IBaseFilter}
};

static void join(const char *name, const GUID *id, const GUID *face)
{
	IUnknown *part = (void *)7, *shown = NULL, *found = NULL;
	references = 1;
	HRESULT status = CoCreateInstance(id, &whole, CLSCTX_INPROC_SERVER, face, (void **)&part);
	note("%s: by face %x %d", name, (UINT)status, part == NULL ? 0 : part == (void *)7 ? 7 : 1);
	if (SUCCEEDED(status))
		IUnknown_Release(part);
	references = 1;
	part = (void *)7;
	status = CoCreateInstance(id, &whole, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&part);
	note(" part %x %d\n", (UINT)status, part == NULL ? 0 : part == (void *)7 ? 7 : part == &whole ? 2 : 1);
	if (FAILED(status))
		return;
	note(" counts %d", (int)references);
	note(" %d", (int)count_of(part));
	status = IUnknown_QueryInterface(part, &IID_IUnknown, (void **)&shown);
	note(" itself %x %d", (UINT)status, shown == part);
	if (SUCCEEDED(status))
		IUnknown_Release(shown);
	shown = NULL;
	status = IUnknown_QueryInterface(part, face, (void **)&shown);
	note(" face %x %d", (UINT)status, shown != NULL);
	note(" counts %d", (int)references);
	note(" %d", (int)count_of(part));
	if (shown) {
		note(" %d", (int)count_of(shown));
		status = IUnknown_QueryInterface(shown, &IID_IUnknown, (void **)&found);
		note(" whole %x %d", (UINT)status, found == &whole);
		if (SUCCEEDED(status))
			IUnknown_Release(found);
		found = NULL;
		status = IUnknown_QueryInterface(shown, face, (void **)&found);
		note(" %x", (UINT)status);
		status = IUnknown_QueryInterface(shown, &own_face, (void **)&found);
		note(" own %x %d", (UINT)status, found == &whole);
		if (SUCCEEDED(status))
			IUnknown_Release(found);
		IUnknown_Release(shown);
	}
	status = IUnknown_QueryInterface(part, &own_face, (void **)&found);
	note(" unknown %x", (UINT)status);
	const ULONG left = IUnknown_Release(part);
	note(" left %d counts %d\n", (int)left, (int)references);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	for (int at = 0; at < ARRAYSIZE(classes); ++at)
		join(classes[at].name, classes[at].id, classes[at].face);
	CoUninitialize();
	measured_end();
}
