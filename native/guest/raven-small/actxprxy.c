/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* actxprxy.dll: installers load and register it for the interfaces of ActiveX documents and controls. None of
 * them has a proxy here, so the library offers no class. */
#include <windows.h>

#define EXPORT __declspec(dllexport)

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *reserved)
{
	(void)self;
	(void)reason;
	(void)reserved;
	return TRUE;
}

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
	(void)clsid;
	(void)iid;
	if (!out)
		return E_POINTER;
	*out = NULL;
	return CLASS_E_CLASSNOTAVAILABLE;
}

EXPORT HRESULT WINAPI DllCanUnloadNow(void)
{
	return S_OK;
}

EXPORT HRESULT WINAPI DllRegisterServer(void)
{
	return S_OK;
}

EXPORT HRESULT WINAPI DllUnregisterServer(void)
{
	return S_OK;
}
