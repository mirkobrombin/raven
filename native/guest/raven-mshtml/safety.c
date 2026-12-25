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
