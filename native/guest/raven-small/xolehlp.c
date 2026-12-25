/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* xolehlp.dll: the way to the coordinator of distributed transactions, which is a service that does not run here. */
#include <windows.h>
#include <transact.h>

#define EXPORT __declspec(dllexport)

static HRESULT unreachable(void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return XACT_E_CONNECTION_DOWN;
}

EXPORT HRESULT __cdecl DtcGetTransactionManager(char *host, char *name, REFIID riid, DWORD reserved, WORD size, void *data, void **out) { return unreachable(out); }
EXPORT HRESULT __cdecl DtcGetTransactionManagerC(char *host, char *name, REFIID riid, DWORD reserved, WORD size, void *data, void **out) { return unreachable(out); }
EXPORT HRESULT __cdecl DtcGetTransactionManagerExA(char *host, char *name, REFIID riid, DWORD options, void *data, void **out) { return unreachable(out); }
EXPORT HRESULT __cdecl DtcGetTransactionManagerExW(WCHAR *host, WCHAR *name, REFIID riid, DWORD options, void *data, void **out) { return unreachable(out); }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
