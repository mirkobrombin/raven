/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the classes the library makes through COM, and the exports COM looks for. */
#include <windows.h>
#include <transact.h>
#include <initguid.h>
#define DBINITCONSTANTS
#include "ado.h"

#define ADO_ID(number) {number, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x6d, 0x2e, 0xa4}}
const IID IID__ADOCollection = ADO_ID(0x512);
const IID IID__ADODynaCollection = ADO_ID(0x513);
const IID IID__ADO = ADO_ID(0x534);
const IID IID_Error = ADO_ID(0x500);
const IID IID_Errors = ADO_ID(0x501);
const IID IID_Command15 = ADO_ID(0x508);
const IID IID_Command25 = ADO_ID(0x54e);
const IID IID__Command = {0xb08400bd, 0xf9d1, 0x4d02, {0xb8, 0x56, 0x71, 0xd5, 0xdb, 0xa1, 0x23, 0xe9}};
const IID IID_ConnectionEventsVt = ADO_ID(0x402);
const IID IID_RecordsetEventsVt = ADO_ID(0x403);
const IID DIID_ConnectionEvents = ADO_ID(0x400);
const IID DIID_RecordsetEvents = ADO_ID(0x266);
const IID IID_Connection15 = ADO_ID(0x515);
const IID IID__Connection = ADO_ID(0x550);
const IID IID_ADOConnectionConstruction15 = ADO_ID(0x516);
const IID IID_ADOConnectionConstruction = ADO_ID(0x551);
const IID IID__Record = ADO_ID(0x562);
const IID IID__Stream = ADO_ID(0x565);
const IID IID_ADORecordConstruction = ADO_ID(0x567);
const IID IID_ADOStreamConstruction = ADO_ID(0x568);
const IID IID_ADOCommandConstruction = ADO_ID(0x517);
const IID IID_Recordset15 = ADO_ID(0x50e);
const IID IID_Recordset20 = ADO_ID(0x54f);
const IID IID_Recordset21 = ADO_ID(0x555);
const IID IID__Recordset = ADO_ID(0x556);
const IID IID_ADORecordsetConstruction = ADO_ID(0x283);
const IID IID_Field15 = ADO_ID(0x505);
const IID IID_Field20 = ADO_ID(0x54c);
const IID IID_Field = ADO_ID(0x569);
const IID IID_Fields15 = ADO_ID(0x506);
const IID IID_Fields20 = ADO_ID(0x54d);
const IID IID_Fields = ADO_ID(0x564);
const IID IID__Parameter = ADO_ID(0x50c);
const IID IID_Parameters = ADO_ID(0x50d);
const IID IID_Property = ADO_ID(0x503);
const IID IID_Properties = ADO_ID(0x504);

static const CLSID connection_class = ADO_ID(0x514), command_class = ADO_ID(0x507), recordset_class = ADO_ID(0x535), parameter_class = ADO_ID(0x50b),
	record_class = ADO_ID(0x560), stream_class = ADO_ID(0x566);

HINSTANCE module;
LONG objects;

void *allocate(size_t size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void release_memory(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

WCHAR *copy_text(const WCHAR *text)
{
	WCHAR *const made = text ? allocate((lstrlenW(text) + 1) * sizeof(WCHAR)) : NULL;
	if (made)
		lstrcpyW(made, text);
	return made;
}

BSTR text_of(const WCHAR *text) { return SysAllocString(text ? text : L""); }

static const struct {
	const CLSID *id;
	HRESULT (*make)(IUnknown *outer, REFIID riid, void **out);
} classes[] = {
	{&connection_class, connection_create}, {&command_class, command_create}, {&recordset_class, recordset_create}, {&parameter_class, parameter_create},
	{&record_class, record_create}, {&stream_class, stream_create},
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
	if (!out)
		return E_POINTER;
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : classes[face - factories].make(outer, riid, out);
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
	release_types();
	return S_OK;
}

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
