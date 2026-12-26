/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The classes and exports of amstream.dll. */
#include "amstream.h"
#include "../raven-quartz/classes.h"

static HRESULT new_film(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, (void)outer, make_film(iid, out); }
static HRESULT new_hub(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_hub(outer, iid, out); }
static HRESULT new_data(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, (void)outer, make_audio_data(iid, out); }

static HRESULT new_stream(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	channel *made;
	HRESULT status = same(identity, &CLSID_AMAudioStream) ? make_sound_channel(&MSPID_PrimaryAudio, STREAMTYPE_READ, &made) :
		make_picture_channel(NULL, &MSPID_PrimaryVideo, STREAMTYPE_READ, &made);
	(void)outer;
	if (FAILED(status))
		return status;
	status = query_channel(made, iid, out);
	release_channel(made);
	return status;
}

static const class_entry classes[] = {{&CLSID_AMMultiMediaStream, new_film, OVERLOOKS}, {&CLSID_MediaStreamFilter, new_hub, JOINS_ALONE},
	{&CLSID_AMDirectDrawStream, new_stream, OVERLOOKS}, {&CLSID_AMAudioStream, new_stream, OVERLOOKS}, {&CLSID_AMAudioData, new_data, OVERLOOKS}};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID identity, REFIID iid, void **out) { return give_class(classes, ARRAYSIZE(classes), identity, iid, out); }
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
EXPORT HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
EXPORT HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
