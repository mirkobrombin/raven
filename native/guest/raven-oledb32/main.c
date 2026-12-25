/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven oledb32 component: the classes the library makes through COM, and the exports COM looks for. */
#include <windows.h>
/* The library of identifiers has those of transactions. */
#include <transact.h>
#define INITGUID
#define DBINITCONSTANTS
#include "data.h"

const IID IID_IDBPromptInitialize = {0x2206ccb0, 0x19c1, 0x11d1, {0x89, 0xe0, 0x00, 0xc0, 0x4f, 0xd7, 0xa8, 0x29}};

HINSTANCE module;
LONG objects;

void *allocate(size_t size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void release_memory(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

static const struct {
	const CLSID *id;
	HRESULT (*make)(IUnknown *outer, REFIID riid, void **out);
} classes[] = {
	{&CLSID_OLEDB_CONVERSIONLIBRARY, create_converter}, {&CLSID_EXTENDEDERRORINFO, create_errors}, {&CLSID_MSDAINITIALIZE, create_initializer},
	{&CLSID_DataLinks, create_initializer},
};

/* The factories live as long as the library, one for each class. */
static IClassFactory factories[ARRAYSIZE(classes)];

static HRESULT WINAPI factory_QueryInterface(IClassFactory *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory) ? face : NULL;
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
	if (reason == DLL_PROCESS_ATTACH) {
		module = instance;
		DisableThreadLibraryCalls(instance);
	}
	return TRUE;
}
