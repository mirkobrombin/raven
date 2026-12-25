/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: the classes the library makes through COM, and the exports COM looks for. */
#include <initguid.h>
#include "chm.h"

DEFINE_GUID(CLSID_library, 0x5d02926a, 0x212e, 0x11d0, 0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec);
DEFINE_GUID(CLSID_store, 0x9d148290, 0xb9c8, 0x11d0, 0xa4, 0xcc, 0x00, 0x00, 0xf8, 0x01, 0x49, 0xf6);
DEFINE_GUID(CLSID_protocol, 0x9d148291, 0xb9c8, 0x11d0, 0xa4, 0xcc, 0x00, 0x00, 0xf8, 0x01, 0x49, 0xf6);

LONG objects;

void *allocate(size_t size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void release_memory(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

/* ---- the classes ---- */

static const struct {
	const CLSID *id;
	HRESULT (*make)(IUnknown *outer, REFIID riid, void **out);
} classes[] = {{&CLSID_library, create_library}, {&CLSID_store, create_parser}, {&CLSID_protocol, create_protocol}};

/* The factories live as long as the library, one for each class. */
static IClassFactory factories[ARRAYSIZE(classes)];

static HRESULT WINAPI factory_QueryInterface(IClassFactory *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory) ? face : NULL;
	/* A name is parsed by the class, without an object of it. */
	if (!*out && classes[face - factories].make == create_parser)
		return create_parser(NULL, riid, out);
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef(IClassFactory *face) { return 2; }

static ULONG WINAPI factory_Release(IClassFactory *face) { return 1; }

static HRESULT WINAPI factory_CreateInstance(IClassFactory *face, IUnknown *outer, REFIID riid, void **out)
{
	return out ? classes[face - factories].make(outer, riid, out) : E_POINTER;
}

static HRESULT WINAPI factory_LockServer(IClassFactory *face, BOOL lock)
{
	if (lock)
		InterlockedIncrement(&objects);
	else
		InterlockedDecrement(&objects);
	return S_OK;
}

static IClassFactoryVtbl factory_methods = {factory_QueryInterface, factory_AddRef, factory_Release, factory_CreateInstance, factory_LockServer};

HRESULT WINAPI DllGetClassObject(REFCLSID id, REFIID riid, void **out)
{
	int index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (index = 0; index < (int)ARRAYSIZE(classes); ++index)
		if (IsEqualGUID(id, classes[index].id)) {
			factories[index].lpVtbl = &factory_methods;
			return factory_QueryInterface(factories + index, riid, out);
		}
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }

/* The classes are registered with the rest of the system's. */
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }

HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
