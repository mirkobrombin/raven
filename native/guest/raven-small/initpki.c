/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* initpki.dll: registers what trust in signatures needs, all of which is there from the start here. */
#include <windows.h>

#define EXPORT __declspec(dllexport)

EXPORT BOOL WINAPI InitializePKI(void) { return TRUE; }
EXPORT HRESULT WINAPI DllInstall(BOOL install, const WCHAR *parameters) { return S_OK; }
EXPORT HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
EXPORT HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
