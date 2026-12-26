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

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *reserved)
{
	(void)self;
	(void)reason;
	(void)reserved;
	return TRUE;
}

/* ---- The class, which is there also before the program starts COM ---- */

static HRESULT WINAPI maker_QueryInterface(IClassFactory *self, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IClassFactory))
		return E_NOINTERFACE;
	*out = self;
	return S_OK;
}

/* The one maker lives as long as the library. */
static ULONG WINAPI maker_AddRef(IClassFactory *self)
{
	(void)self;
	return 2;
}

static ULONG WINAPI maker_Release(IClassFactory *self)
{
	(void)self;
	return 1;
}

static HRESULT WINAPI maker_CreateInstance(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	(void)self;
	return CoCreateInstance(&manager, outer, CLSCTX_INPROC_SERVER, iid, out);
}

static HRESULT WINAPI maker_LockServer(IClassFactory *self, BOOL lock)
{
	(void)self;
	(void)lock;
	return S_OK;
}

static const IClassFactoryVtbl maker_table = {maker_QueryInterface, maker_AddRef, maker_Release, maker_CreateInstance, maker_LockServer};
static IClassFactory maker = {(IClassFactoryVtbl *)&maker_table};

/* The library has one class and answers with it whatever is asked for. */
EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
	(void)clsid;
	return maker_QueryInterface(&maker, iid, out);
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
