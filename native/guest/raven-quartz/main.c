/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what quartz.dll exports. */
#include "classes.h"

HRESULT make_mapper(REFIID iid, void **out);

/* ---- classes ---- */

static HRESULT new_graph(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_graph(outer, iid, out); }
static HRESULT new_reader(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, (void)outer, make_reader(iid, out); }
static HRESULT new_splitter(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)outer, make_splitter(identity, iid, out); }
static HRESULT new_sound(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, (void)outer, make_sound_renderer(iid, out); }
static HRESULT new_video(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)outer, make_video_renderer(identity, iid, out); }
static HRESULT new_clock(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, (void)outer, make_system_clock(iid, out); }
static HRESULT new_mapper(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, (void)outer, make_mapper(iid, out); }

static HRESULT new_allocator(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	IMemAllocator *made;
	HRESULT status = make_allocator(&made);
	(void)identity, (void)outer;
	if (FAILED(status))
		return status;
	status = IMemAllocator_QueryInterface(made, iid, out);
	IMemAllocator_Release(made);
	return status;
}

static const class_entry classes[] = {
	{&CLSID_FilterGraph, new_graph, TRUE}, {&CLSID_FilterGraphNoThread, new_graph, TRUE}, {&CLSID_AsyncReader, new_reader, FALSE},
	{&CLSID_AviSplitter, new_splitter, FALSE}, {&CLSID_MPEG1Splitter, new_splitter, FALSE}, {&CLSID_DSoundRender, new_sound, FALSE},
	{&CLSID_AudioRender, new_sound, FALSE}, {&CLSID_VideoRenderer, new_video, FALSE}, {&CLSID_VideoRendererDefault, new_video, FALSE},
	{&CLSID_VideoMixingRenderer, new_video, FALSE}, {&CLSID_VideoMixingRenderer9, new_video, FALSE}, {&CLSID_SystemClock, new_clock, FALSE},
	{&CLSID_MemoryAllocator, new_allocator, FALSE}, {&CLSID_FilterMapper2, new_mapper, FALSE}
};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID identity, REFIID iid, void **out) { return give_class(classes, ARRAYSIZE(classes), identity, iid, out); }
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
/* The runtime registers the classes itself. */
EXPORT HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
EXPORT HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}

/* ---- errors ---- */
