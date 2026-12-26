/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the library gives out: its classes, and functions that make the same objects without COM. */
#include "msctf.h"

#include <inputscope.h>

static const CLSID bar_items_class = {0xb9931692, 0xa2b3, 0x4fab, {0xbf, 0x33, 0x9e, 0xc6, 0xf9, 0xfb, 0x96, 0xac}};
static const CLSID *const classes[] = {&CLSID_TF_ThreadMgr, &CLSID_TF_InputProcessorProfiles, &CLSID_TF_CategoryMgr, &CLSID_TF_DisplayAttributeMgr,
	&CLSID_TF_LangBarMgr, &bar_items_class};

static HRESULT (*const makers[])(IUnknown *outer, REFIID riid, void **out) = {create_manager, create_profiles, create_categories, create_attributes, create_bar,
	create_bar_items};

typedef struct {
	IClassFactory IClassFactory_iface;
	UINT class;
} factory;

static HRESULT WINAPI factory_query(IClassFactory *iface, REFIID riid, void **out)
{
	static const interface_place places[] = {{&IID_IUnknown, 0}, {&IID_IClassFactory, 0}};
	return find_interface(iface, places, COUNT(places), riid, out);
}

static ULONG WINAPI factory_add(IClassFactory *iface) { return 2; }
static ULONG WINAPI factory_release(IClassFactory *iface) { return 1; }

static HRESULT WINAPI factory_create(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
	return out ? makers[((factory *)iface)->class](outer, riid, out) : E_INVALIDARG;
}

static HRESULT WINAPI factory_lock(IClassFactory *iface, BOOL locked)
{
	if (locked)
		InterlockedIncrement(&objects);
	else
		InterlockedDecrement(&objects);
	return S_OK;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
	static IClassFactoryVtbl methods = {factory_query, factory_add, factory_release, factory_create, factory_lock};
	static factory all[] = {{{&methods}, 0}, {{&methods}, 1}, {{&methods}, 2}, {{&methods}, 3}, {{&methods}, 4}, {{&methods}, 5}};
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	for (UINT index = 0; index < COUNT(classes); ++index)
		if (IsEqualCLSID(clsid, classes[index]))
			return factory_query(&all[index].IClassFactory_iface, riid, out);
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

#define MAKER(name, interface_type, make) \
	HRESULT WINAPI name(interface_type **out) { return out ? make(NULL, &IID_##interface_type, (void **)out) : E_INVALIDARG; }

MAKER(TF_CreateThreadMgr, ITfThreadMgr, create_manager)
MAKER(TF_CreateInputProcessorProfiles, ITfInputProcessorProfiles, create_profiles)
MAKER(TF_CreateCategoryMgr, ITfCategoryMgr, create_categories)
MAKER(TF_CreateDisplayAttributeMgr, ITfDisplayAttributeMgr, create_attributes)
MAKER(TF_CreateLangBarMgr, ITfLangBarMgr, create_bar)
MAKER(TF_CreateLangBarItemMgr, ITfLangBarItemMgr, create_bar_items)

/* The manager the thread has already, if any. */
HRESULT WINAPI TF_GetThreadMgr(ITfThreadMgr **out)
{
	manager *const own = current_manager();
	if (!out)
		return E_INVALIDARG;
	*out = (ITfThreadMgr *)(own ? manager_interface(own) : NULL);
	if (own)
		CALL(*out, AddRef);
	return own ? S_OK : S_FALSE;
}

HRESULT WINAPI TF_GetGlobalCompartment(ITfCompartmentMgr **out) { return global_compartments(out); }
BOOL WINAPI TF_InitMlngInfo(void) { return TRUE; }
HRESULT WINAPI TF_InvalidAssemblyListCacheIfExist(void) { return S_OK; }
HRESULT WINAPI TF_InvalidAssemblyListCache(void) { return S_OK; }
BOOL WINAPI TF_IsCtfmonRunning(void) { return FALSE; }

/* What a window is for, a number or an address for instance, is only a hint for touch keyboards: it is kept on the window. */
static const WCHAR scope_property[] = L"RavenInputScope";

HRESULT WINAPI SetInputScope(HWND window, InputScope scope)
{
	if (!IsWindow(window))
		return E_INVALIDARG;
	if (scope == IS_DEFAULT)
		RemovePropW(window, scope_property);
	else if (!SetPropW(window, scope_property, (HANDLE)(LONG_PTR)scope))
		return E_FAIL;
	return S_OK;
}

HRESULT WINAPI SetInputScopes(HWND window, const InputScope *scopes, UINT scope_count, WCHAR **phrases, UINT phrase_count, WCHAR *expression, WCHAR *grammar)
{
	return SetInputScope(window, scopes && scope_count ? scopes[0] : IS_DEFAULT);
}

HRESULT WINAPI SetInputScopeXML(HWND window, WCHAR *text) { return IsWindow(window) ? S_OK : E_INVALIDARG; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(instance);
		manager_start();
	}
	return TRUE;
}
