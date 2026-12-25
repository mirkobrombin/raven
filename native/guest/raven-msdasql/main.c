/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the classes the library makes through COM, and the library that converts values for it. */
#include <windows.h>
/* The library of identifiers has those of transactions. */
#include <transact.h>
#define INITGUID
#define DBINITCONSTANTS
#include "provider.h"
#include <msdadc.h>

LONG objects;

static const CLSID error_lookup = {0xc8b522cc, 0x5cf3, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
static IDataConvert *library;

void *allocate(size_t size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void release_memory(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

/* One converter serves all threads for as long as the provider is loaded. */
static IDataConvert *converter(void)
{
	IDataConvert *made;
	if (!library && SUCCEEDED(CoCreateInstance(&CLSID_OLEDB_CONVERSIONLIBRARY, NULL, CLSCTX_INPROC_SERVER, &IID_IDataConvert, (void **)&made)) &&
		InterlockedCompareExchangePointer((void **)&library, made, NULL))
		IDataConvert_Release(made);
	return library;
}

DBSTATUS convert_value(DBTYPE from, DBTYPE to, DBLENGTH length, DBLENGTH *out_length, const void *data, void *out, DBLENGTH room, BYTE precision, BYTE scale)
{
	IDataConvert *const with = converter();
	DBSTATUS status = DBSTATUS_E_CANTCREATE;
	if (with)
		IDataConvert_DataConvert(with, from, to, length, out_length, (void *)data, out, room, DBSTATUS_S_OK, &status, precision, scale, DBDATACONVERT_DEFAULT);
	return status;
}

HRESULT can_convert(DBTYPE from, DBTYPE to)
{
	IDataConvert *const with = converter();
	return with ? IDataConvert_CanConvert(with, from, to) : E_FAIL;
}

static const struct {
	const CLSID *id;
	HRESULT (*make)(IUnknown *outer, REFIID riid, void **out);
} classes[] = {{&CLSID_MSDASQL, create_source}, {&error_lookup, create_lookup}};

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

static HRESULT WINAPI factory_LockServer(IClassFactory *face, WINBOOL lock)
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

HRESULT WINAPI DllCanUnloadNow(void)
{
	if (objects)
		return S_FALSE;
	if (library)
		IDataConvert_Release(library);
	library = NULL;
	return S_OK;
}

/* The classes are registered with the rest of the system's. */
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }

HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
