/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What Raven's script engines share: making an object for a script, which a program that shows pages from elsewhere may refuse. */
#ifndef RAVEN_HOST_SAFETY_H
#define RAVEN_HOST_SAFETY_H

#include <windows.h>
#include <activscp.h>
#include <objsafe.h>
#include <servprov.h>
#include <urlmon.h>

/* The program's say over what its scripts do, or NULL when it has none. */
static inline IInternetHostSecurityManager *host_manager(IActiveScriptSite *site)
{
	IInternetHostSecurityManager *manager = NULL;
	IServiceProvider *services = NULL;
	if (!site || FAILED(site->lpVtbl->QueryInterface(site, &IID_IServiceProvider, (void **)&services)) || !services)
		return NULL;
	if (FAILED(services->lpVtbl->QueryService(services, &IID_IInternetHostSecurityManager, &IID_IInternetHostSecurityManager, (void **)&manager)))
		manager = NULL;
	services->lpVtbl->Release(services);
	return manager;
}

/* A program that set INTERFACE_USES_SECURITY_MANAGER is asked first about the class and then about the object. */
static inline HRESULT create_for_host(IActiveScriptSite *site, DWORD safety, const CLSID *clsid, IDispatch **out)
{
	static const GUID confirm_object = {0x10200490, 0xfa38, 0x11d0, {0xac, 0x0e, 0x00, 0xa0, 0xc9, 0x0f, 0xff, 0xc0}};
	const DWORD context = CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER;
	IInternetHostSecurityManager *manager;
	IUnknown *made = NULL;
	DWORD policy = URLPOLICY_DISALLOW, size = 0;
	BYTE *answer = NULL;
	HRESULT hr;
	*out = NULL;
	if (!(safety & INTERFACE_USES_SECURITY_MANAGER))
		return CoCreateInstance(clsid, NULL, context, &IID_IDispatch, (void **)out);
	manager = host_manager(site);
	if (!manager)
		return E_ACCESSDENIED;
	hr = manager->lpVtbl->ProcessUrlAction(manager, URLACTION_ACTIVEX_RUN, (BYTE *)&policy, sizeof(policy), (BYTE *)clsid, sizeof(*clsid), 0, 0);
	if (SUCCEEDED(hr) && policy != URLPOLICY_ALLOW)
		hr = E_ACCESSDENIED;
	if (SUCCEEDED(hr))
		hr = CoCreateInstance(clsid, NULL, context, &IID_IUnknown, (void **)&made);
	if (SUCCEEDED(hr)) {
		struct CONFIRMSAFETY confirm = { *clsid, made, 0 };
		hr = manager->lpVtbl->QueryCustomPolicy(manager, &confirm_object, &answer, &size, (BYTE *)&confirm, sizeof(confirm), 0);
		if (SUCCEEDED(hr) && (!answer || size < sizeof(DWORD) || *(DWORD *)answer != URLPOLICY_ALLOW))
			hr = E_ACCESSDENIED;
		CoTaskMemFree(answer);
	}
	if (SUCCEEDED(hr))
		hr = made->lpVtbl->QueryInterface(made, &IID_IDispatch, (void **)out);
	if (made)
		made->lpVtbl->Release(made);
	manager->lpVtbl->Release(manager);
	return hr;
}

#endif
