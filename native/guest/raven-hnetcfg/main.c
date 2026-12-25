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

HRESULT WINAPI DllGetClassObject(REFCLSID class, REFIID riid, void **out)
{
	int index;
	*out = NULL;
	for (index = 0; index < (int)ARRAYSIZE(classes); ++index)
		if (IsEqualGUID(class, classes[index].class))
			return class_object(classes[index].create, riid, out);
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
