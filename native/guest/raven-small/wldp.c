/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* wldp.dll: the policy of a locked-down Windows, which lets only known programs run. This system is not locked down: everything is allowed. */
#include <windows.h>

#define EXPORT __declspec(dllexport)

typedef struct {
	DWORD revision, kind;
	LPCWSTR source;
	HANDLE handle;
} host_information;

EXPORT HRESULT WINAPI WldpGetLockdownPolicy(host_information *host, PDWORD state, DWORD flags)
{
	if (!state)
		return E_INVALIDARG;
	*state = 0;
	return S_OK;
}

EXPORT HRESULT WINAPI WldpIsClassInApprovedList(REFCLSID class, host_information *host, PBOOL approved, DWORD flags)
{
	if (!approved || !class)
		return E_INVALIDARG;
	*approved = TRUE;
	return S_OK;
}

EXPORT HRESULT WINAPI WldpIsDynamicCodePolicyEnabled(PBOOL enabled)
{
	if (!enabled)
		return E_INVALIDARG;
	*enabled = FALSE;
	return S_OK;
}

EXPORT HRESULT WINAPI WldpSetDynamicCodeTrust(HANDLE file) { return file ? S_OK : E_INVALIDARG; }
EXPORT HRESULT WINAPI WldpSetDynamicCodeTrust2(HANDLE file, DWORD flags) { return file ? S_OK : E_INVALIDARG; }
EXPORT HRESULT WINAPI WldpQueryDynamicCodeTrust(HANDLE file, PVOID image, ULONG size) { return file || image ? S_OK : E_INVALIDARG; }
EXPORT HRESULT WINAPI WldpQueryDynamicCodeTrust2(HANDLE file, PVOID image, ULONG size, DWORD flags) { return file || image ? S_OK : E_INVALIDARG; }

/* WLDP_EXECUTION_POLICY_ALLOWED */
static HRESULT allow(int *policy)
{
	if (!policy)
		return E_INVALIDARG;
	*policy = 1;
	return S_OK;
}

EXPORT HRESULT WINAPI WldpCanExecuteFile(REFGUID host, int options, HANDLE file, LPCWSTR information, int *policy) { return allow(policy); }
EXPORT HRESULT WINAPI WldpCanExecuteBuffer(REFGUID host, int options, const BYTE *bytes, ULONG size, LPCWSTR information, int *policy) { return allow(policy); }
EXPORT HRESULT WINAPI WldpCanExecuteStream(REFGUID host, int options, IUnknown *stream, LPCWSTR information, int *policy) { return allow(policy); }

EXPORT HRESULT WINAPI WldpQueryWindowsLockdownMode(int *mode)
{
	if (!mode)
		return E_INVALIDARG;
	*mode = 0;
	return S_OK;
}

EXPORT HRESULT WINAPI WldpQueryWindowsLockdownRestriction(int *restriction)
{
	if (!restriction)
		return E_INVALIDARG;
	*restriction = 0;
	return S_OK;
}

EXPORT HRESULT WINAPI WldpSetWindowsLockdownRestriction(int restriction) { return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
