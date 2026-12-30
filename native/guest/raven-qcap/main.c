/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the classes of qcap.dll. */
#include "qcap.h"

static const class_entry classes[] = {{&CLSID_CaptureGraphBuilder, new_builder, JOINS}, {&CLSID_CaptureGraphBuilder2, new_builder, JOINS}, {&CLSID_InfTee, new_tee, JOINS}, {&CLSID_SmartTee, new_tee, JOINS},
	{&CLSID_FileWriter, new_writer, JOINS}, {&CLSID_AviDest, new_mixer, JOINS}, {&CLSID_AVICo, new_compressor, JOINS}};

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
