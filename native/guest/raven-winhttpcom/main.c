/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven winhttpcom component: the class for COM. */
#include <initguid.h>
#include "winhttpcom.h"

HRESULT WINAPI DllGetClassObject(REFCLSID class, REFIID riid, void **out)
{
	*out = NULL;
	return IsEqualGUID(class, &CLSID_WinHttpRequest) ? class_object(http_create, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }
/* The class is in the registry of every prefix. */
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
