/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: its classes. */
#include <initguid.h>
#include "wuapi.h"

DEFINE_GUID(CLSID_Searcher, 0xb699e5e8, 0x67ff, 0x4177, 0x88, 0xb0, 0x36, 0x84, 0xa3, 0x38, 0x8b, 0xfb);
DEFINE_GUID(CLSID_Downloader, 0x5baf654a, 0x5a07, 0x4264, 0xa2, 0x55, 0x9f, 0xf5, 0x4c, 0x71, 0x51, 0xe7);
DEFINE_GUID(CLSID_Updates, 0x13639463, 0x00db, 0x4646, 0x80, 0x3d, 0x52, 0x80, 0x26, 0x14, 0x0d, 0x88);
DEFINE_GUID(CLSID_Strings, 0x72c97d74, 0x7c3b, 0x40ae, 0xb7, 0x7d, 0xab, 0xdb, 0x22, 0xeb, 0xa6, 0xfb);
DEFINE_GUID(CLSID_Proxy, 0x650503cf, 0x9108, 0x4ddc, 0xa2, 0xce, 0x6c, 0x23, 0x41, 0xe1, 0xc5, 0x82);
DEFINE_GUID(CLSID_Services, 0xf8d253d9, 0x89a4, 0x4daa, 0x87, 0xb6, 0x11, 0x68, 0x36, 0x9f, 0x0b, 0x21);

static const struct {
	const CLSID *class;
	HRESULT (*create)(IDispatch **out);
} classes[] = {{&CLSID_UpdateSession, session_create}, {&CLSID_Searcher, searcher_create}, {&CLSID_Downloader, downloader_create},
	{&CLSID_UpdateInstaller, installer_create}, {&CLSID_AutomaticUpdates, automatic_create}, {&CLSID_SystemInformation, system_create},
	{&CLSID_WindowsUpdateAgentInfo, agent_create}, {&CLSID_Updates, updates_create}, {&CLSID_Strings, strings_create}, {&CLSID_Proxy, proxy_create},
	{&CLSID_Services, manager_create}};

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
