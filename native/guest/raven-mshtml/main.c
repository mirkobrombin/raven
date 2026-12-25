/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: what the library exports, the classes it makes and the dialogs and applications it runs. */
#include "page.h"

HINSTANCE module;
LONG objects;

static const CLSID own_application = {0x3050f5c8, 0x98b5, 0x11cf, {0xbb, 0x82, 0x00, 0xaa, 0x00, 0xbd, 0xce, 0x0b}};
static const CLSID own_archive = {0x3050f3d9, 0x98b5, 0x11cf, {0xbb, 0x82, 0x00, 0xaa, 0x00, 0xbd, 0xce, 0x0b}};
static const CLSID own_resource = {0x3050f3bc, 0x98b5, 0x11cf, {0xbb, 0x82, 0x00, 0xaa, 0x00, 0xbd, 0xce, 0x0b}};
static const CLSID own_about = {0x3050f406, 0x98b5, 0x11cf, {0xbb, 0x82, 0x00, 0xaa, 0x00, 0xbd, 0xce, 0x0b}};

typedef HRESULT (*maker)(IUnknown *outer, REFIID riid, void **out);

static const struct {
	const CLSID *id;
	maker make;
} classes[] = {{&CLSID_HTMLDocument, create_document}, {&own_application, create_document}, {&own_archive, create_document},
	{&own_resource, create_protocol}, {&own_about, create_protocol}};

typedef struct {
	IClassFactory face;
	maker make;
} factory;

static HRESULT WINAPI factory_QueryInterface(IClassFactory *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef(IClassFactory *face) { return 2; }
static ULONG WINAPI factory_Release(IClassFactory *face) { return 1; }

static HRESULT WINAPI factory_CreateInstance(IClassFactory *face, IUnknown *outer, REFIID riid, void **out)
{
	return CONTAINING_RECORD(face, factory, face)->make(outer, riid, out);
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
static factory factories[ARRAYSIZE(classes)];

HRESULT WINAPI DllGetClassObject(REFCLSID id, REFIID riid, void **out)
{
	int index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (index = 0; index < ARRAYSIZE(classes); ++index)
		if (IsEqualGUID(id, classes[index].id)) {
			factories[index].face.lpVtbl = &factory_methods;
			factories[index].make = classes[index].make;
			return IClassFactory_QueryInterface(&factories[index].face, riid, out);
		}
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }
HRESULT WINAPI DllInstall(BOOL install, LPCWSTR line) { return S_OK; }

HRESULT WINAPI DllEnumClassObjects(int index, CLSID *id, IUnknown **out)
{
	if (index < 0 || index >= ARRAYSIZE(classes))
		return S_FALSE;
	*id = *classes[index].id;
	return DllGetClassObject(id, &IID_IUnknown, (void **)out);
}

HRESULT WINAPI ShowHTMLDialog(HWND parent, IMoniker *moniker, VARIANT *arguments, WCHAR *options, VARIANT *result)
{
	return moniker ? show_dialog(parent, NULL, moniker, arguments, options, result, TRUE, NULL) : E_INVALIDARG;
}

HRESULT WINAPI ShowHTMLDialogEx(HWND parent, IMoniker *moniker, DWORD flags, VARIANT *arguments, WCHAR *options, VARIANT *result)
{
	const BOOL modal = !(flags & HTMLDLG_MODELESS);
	return moniker ? show_dialog(parent, NULL, moniker, arguments, options, modal ? result : NULL, modal, NULL) : E_INVALIDARG;
}

HRESULT WINAPI ShowModelessHTMLDialog(HWND parent, IMoniker *moniker, VARIANT *arguments, VARIANT *options, IHTMLWindow2 **out)
{
	window *made = NULL;
	const BSTR words = options ? text_of(options) : NULL;
	HRESULT status = moniker ? show_dialog(parent, NULL, moniker, arguments, words, NULL, FALSE, &made) : E_INVALIDARG;
	SysFreeString(words);
	if (out)
		*out = NULL;
	if (made) {
		if (out)
			status = object_query(&made->base, &IID_IHTMLWindow2, (void **)out);
		object_drop(&made->base);
	}
	return status;
}

HRESULT WINAPI CreateHTMLPropertyPage(IMoniker *moniker, IPropertyPage **out) { return *out = NULL, E_NOTIMPL; }

HRESULT WINAPI RunHTMLApplication(HINSTANCE instance, HINSTANCE before, LPSTR line, int show)
{
	WCHAR *const own = widen(line ? line : "", -1, CP_ACP);
	const HRESULT ready = OleInitialize(NULL);
	const int result = own ? run_application(own, show) : 1;
	release_memory(own);
	if (SUCCEEDED(ready))
		OleUninitialize();
	return result;
}

/* The number a type library has for a name, spelled just so. */
HRESULT WINAPI MatchExactGetIDsOfNames(ITypeInfo *info, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids, DWORD flags, BOOL any_case,
	ITypeComp *comp)
{
	return info ? ITypeInfo_GetIDsOfNames(info, names, count, ids) : E_INVALIDARG;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		module = instance;
		DisableThreadLibraryCalls(instance);
		return register_views();
	}
	return TRUE;
}
