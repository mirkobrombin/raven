/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: what a page may do. One that came from elsewhere gets only the objects made to be used by such pages; one of the machine
 * itself, or of an HTML application, gets any. */
#include "page.h"
#include <objsafe.h>
#include <comcat.h>

BOOL is_trusted(document *page)
{
	static const WCHAR *const own[] = {L"file:", L"res:", L"mk:", L"its:", L"ms-its:"};
	int index;
	for (; page; page = page->outer) {
		if (page->trusted)
			return TRUE;
		/* A frame without a page of its own goes by the page around it. */
		if (page->address && StrCmpNIW(page->address, L"about:", 6)) {
			for (index = 0; index < ARRAYSIZE(own); ++index)
				if (!StrCmpNIW(page->address, own[index], lstrlenW(own[index])))
					return TRUE;
			return FALSE;
		}
	}
	return FALSE;
}

/* What the program says, where it watches over its pages itself; -1 when it says nothing. */
static int ask_program(document *page, DWORD action, const void *about, DWORD size)
{
	const WCHAR *const address = page->address ? page->address : L"about:blank";
	IInternetSecurityManager *manager = NULL;
	DWORD policy = URLPOLICY_DISALLOW;
	HRESULT status;
	if (FAILED(site_service(page, &IID_IInternetSecurityManager, &IID_IInternetSecurityManager, (void **)&manager)) || !manager)
		return -1;
	status = IInternetSecurityManager_ProcessUrlAction(manager, address, action, (BYTE *)&policy, sizeof policy, (BYTE *)about, size, 0, 0);
	IInternetSecurityManager_Release(manager);
	return FAILED(status) || status == INET_E_DEFAULT_ACTION ? -1 : policy == URLPOLICY_ALLOW;
}

BOOL may_create(document *page, const CLSID *clsid)
{
	const int said = ask_program(page, URLACTION_ACTIVEX_RUN, clsid, sizeof *clsid);
	WCHAR key[120] = L"SOFTWARE\\Microsoft\\Internet Explorer\\ActiveX Compatibility\\";
	DWORD flags = 0, size = sizeof flags;
	StringFromGUID2(clsid, key + lstrlenW(key), 40);
	/* A class may be marked never to be used by a page. */
	if (!RegGetValueW(HKEY_LOCAL_MACHINE, key, L"Compatibility Flags", RRF_RT_REG_DWORD, NULL, &flags, &size) && flags & 0x400)
		return page->trusted;
	return said != 0;
}

static BOOL has_category(const CLSID *clsid, const GUID *category)
{
	WCHAR key[160] = L"CLSID\\";
	HKEY opened;
	StringFromGUID2(clsid, key + lstrlenW(key), 40);
	lstrcatW(key, L"\\Implemented Categories\\");
	StringFromGUID2(category, key + lstrlenW(key), 40);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key, 0, KEY_READ, &opened))
		return FALSE;
	RegCloseKey(opened);
	return TRUE;
}

BOOL may_use(document *page, const CLSID *clsid, IUnknown *made)
{
	static const GUID safe_for_scripting = {0x7dd95801, 0x9882, 0x11cf, {0x9f, 0xa9, 0x00, 0xaa, 0x00, 0x6c, 0x42, 0xc4}};
	IObjectSafety *safety;
	HRESULT status;
	if (is_trusted(page) || ask_program(page, URLACTION_ACTIVEX_OVERRIDE_OBJECT_SAFETY, clsid, sizeof *clsid) == 1)
		return TRUE;
	if (made && SUCCEEDED(IUnknown_QueryInterface(made, &IID_IObjectSafety, (void **)&safety))) {
		status = IObjectSafety_SetInterfaceSafetyOptions(safety, &IID_IDispatch, INTERFACESAFE_FOR_UNTRUSTED_CALLER, INTERFACESAFE_FOR_UNTRUSTED_CALLER);
		IObjectSafety_Release(safety);
		return SUCCEEDED(status);
	}
	return has_category(clsid, &safe_for_scripting);
}

/* ---- for the script engines ---- */

typedef struct {
	IInternetHostSecurityManager face;
	LONG references;
	document *page;
} manager;

static manager *of(IInternetHostSecurityManager *face) { return CONTAINING_RECORD(face, manager, face); }

static HRESULT WINAPI manager_QueryInterface(IInternetHostSecurityManager *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IInternetHostSecurityManager) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IInternetHostSecurityManager_AddRef(face);
	return S_OK;
}

static ULONG WINAPI manager_AddRef(IInternetHostSecurityManager *face) { return InterlockedIncrement(&of(face)->references); }

static ULONG WINAPI manager_Release(IInternetHostSecurityManager *face)
{
	manager *const self = of(face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		object_drop(&self->page->base.base);
		release_memory(self);
	}
	return left;
}

static HRESULT WINAPI manager_GetSecurityId(IInternetHostSecurityManager *face, BYTE *id, DWORD *size, DWORD_PTR reserved)
{
	const WCHAR *const address = of(face)->page->address;
	IInternetSecurityManager *own;
	HRESULT status = CoInternetCreateSecurityManager(NULL, &own, 0);
	if (FAILED(status))
		return status;
	status = IInternetSecurityManager_GetSecurityId(own, address ? address : L"about:blank", id, size, reserved);
	IInternetSecurityManager_Release(own);
	return status;
}

static HRESULT WINAPI manager_ProcessUrlAction(IInternetHostSecurityManager *face, DWORD action, BYTE *policy, DWORD size, BYTE *about, DWORD about_size,
	DWORD flags, DWORD reserved)
{
	BOOL allowed = TRUE;
	if (size < sizeof(DWORD))
		return E_INVALIDARG;
	if (action == URLACTION_ACTIVEX_RUN)
		allowed = about_size >= sizeof(CLSID) && may_create(of(face)->page, (const CLSID *)about);
	else if (ask_program(of(face)->page, action, about, about_size) >= 0)
		allowed = ask_program(of(face)->page, action, about, about_size);
	else
		allowed = is_trusted(of(face)->page);
	*(DWORD *)policy = allowed ? URLPOLICY_ALLOW : URLPOLICY_DISALLOW;
	return allowed ? S_OK : S_FALSE;
}

static HRESULT WINAPI manager_QueryCustomPolicy(IInternetHostSecurityManager *face, REFGUID key, BYTE **policy, DWORD *size, BYTE *about, DWORD about_size,
	DWORD reserved)
{
	static const GUID confirm_object = {0x10200490, 0xfa38, 0x11d0, {0xac, 0x0e, 0x00, 0xa0, 0xc9, 0x0f, 0xff, 0xc0}};
	const struct CONFIRMSAFETY *const confirm = (const struct CONFIRMSAFETY *)about;
	DWORD *made;
	*policy = NULL;
	*size = 0;
	if (!IsEqualGUID(key, &confirm_object) || about_size < sizeof *confirm)
		return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	if (!(made = CoTaskMemAlloc(sizeof *made)))
		return E_OUTOFMEMORY;
	*made = may_use(of(face)->page, &confirm->clsid, confirm->pUnk) ? URLPOLICY_ALLOW : URLPOLICY_DISALLOW;
	*policy = (BYTE *)made;
	*size = sizeof *made;
	return S_OK;
}

static IInternetHostSecurityManagerVtbl manager_methods = {manager_QueryInterface, manager_AddRef, manager_Release, manager_GetSecurityId,
	manager_ProcessUrlAction, manager_QueryCustomPolicy};

HRESULT host_manager_create(document *page, REFIID riid, void **out)
{
	manager *const made = allocate(sizeof *made);
	HRESULT status;
	if (!made)
		return *out = NULL, E_OUTOFMEMORY;
	made->face.lpVtbl = &manager_methods;
	made->references = 1;
	made->page = page;
	object_add(&page->base.base);
	status = IInternetHostSecurityManager_QueryInterface(&made->face, riid, out);
	IInternetHostSecurityManager_Release(&made->face);
	return status;
}
