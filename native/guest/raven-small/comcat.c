/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* comcat.dll: the manager of component categories lives in the system's own COM library. Installers of old programs still load and register this
 * file for it. */
#define COBJMACROS
#include <windows.h>
#include <comcat.h>

#define EXPORT __declspec(dllexport)

static const CLSID manager = {0x0002e005, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

/* The library has one class and answers with it whatever is asked for. */
EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
	(void)clsid;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return CoGetClassObject(&manager, CLSCTX_INPROC_SERVER, NULL, iid, out);
}

/* The objects belong to the other library, and this one stays with it. */
EXPORT HRESULT WINAPI DllCanUnloadNow(void)
{
	return S_FALSE;
}

EXPORT HRESULT WINAPI DllRegisterServer(void)
{
	return S_OK;
}

EXPORT HRESULT WINAPI DllUnregisterServer(void)
{
	return S_OK;
}
