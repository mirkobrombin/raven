/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hnetcfg component: the entry points and the class factories. */
#include "hnetcfg.h"

static HRESULT create_policy(IDispatch **out) { return policy2_create(out); }
static HRESULT create_rule(IDispatch **out) { return (*out = (IDispatch *)rule_new()) ? S_OK : E_OUTOFMEMORY; }

static const struct {
	const CLSID *class;
	HRESULT (*create)(IDispatch **out);
} classes[] = {{&CLSID_NetFwPolicy2, create_policy}, {&CLSID_NetFwRule, create_rule}, {&CLSID_NetFwMgr, manager_create},
	{&CLSID_NetFwAuthorizedApplication, application_create}, {&CLSID_NetFwOpenPort, port_create}, {&CLSID_NetFwProduct, product_create},
	{&CLSID_NetFwProducts, products_create}};

typedef struct {
	IClassFactory face;
	LONG references;
	HRESULT (*create)(IDispatch **out);
} factory;

static HRESULT WINAPI factory_QueryInterface(IClassFactory *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IClassFactory_AddRef(face);
	return S_OK;
}

static ULONG WINAPI factory_AddRef(IClassFactory *face) { return InterlockedIncrement(&((factory *)face)->references); }

static ULONG WINAPI factory_Release(IClassFactory *face)
{
	const ULONG left = InterlockedDecrement(&((factory *)face)->references);
	if (!left) {
		release_memory(face);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI factory_CreateInstance(IClassFactory *face, IUnknown *outer, REFIID riid, void **out)
{
	IDispatch *made;
	HRESULT status;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (FAILED(status = ((factory *)face)->create(&made)))
		return status;
	status = IDispatch_QueryInterface(made, riid, out);
	IDispatch_Release(made);
	return status;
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

HRESULT WINAPI DllGetClassObject(REFCLSID class, REFIID riid, void **out)
{
	int index;
	*out = NULL;
	for (index = 0; index < (int)ARRAYSIZE(classes); ++index)
		if (IsEqualGUID(class, classes[index].class)) {
			factory *const made = allocate(sizeof *made);
			HRESULT status;
			if (!made)
				return E_OUTOFMEMORY;
			made->face.lpVtbl = &factory_methods;
			made->references = 1;
			made->create = classes[index].create;
			InterlockedIncrement(&objects);
			status = IClassFactory_QueryInterface(&made->face, riid, out);
			IClassFactory_Release(&made->face);
			return status;
		}
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }
/* The classes are in the registry of every prefix. */
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
