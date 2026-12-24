/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* ndfapi.dll: network diagnostics, on a machine where no helper takes a problem on. Programs then show only their own message. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define EXPORT __declspec(dllexport)
#define NO_HELPER_CLASS ((HRESULT)0x8008f900)

typedef void *incident;

static HRESULT refuse(incident *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return NO_HELPER_CLASS;
}

EXPORT HRESULT WINAPI NdfCreateIncident(LPCWSTR helper, ULONG count, void *attributes, incident *out) { return refuse(out); }
EXPORT HRESULT WINAPI NdfCreateConnectivityIncident(incident *out) { return refuse(out); }
EXPORT HRESULT WINAPI NdfCreateWebIncident(LPCWSTR address, incident *out) { return refuse(out); }
EXPORT HRESULT WINAPI NdfCreateWebIncidentEx(LPCWSTR address, BOOL by_window, LPWSTR module, incident *out) { return refuse(out); }
EXPORT HRESULT WINAPI NdfCreateDNSIncident(LPCWSTR host, WORD query, incident *out) { return refuse(out); }
EXPORT HRESULT WINAPI NdfCreateSharingIncident(LPCWSTR path, incident *out) { return refuse(out); }
EXPORT HRESULT WINAPI NdfCreateWinSockIncident(UINT_PTR socket, LPCWSTR host, USHORT port, LPCWSTR application, void *user, incident *out) { return refuse(out); }
/* No incident was made, so none can be worked on. */
EXPORT HRESULT WINAPI NdfExecuteDiagnosis(incident handle, HWND parent) { return E_HANDLE; }
EXPORT HRESULT WINAPI NdfDiagnoseIncident(incident handle, ULONG *count, void **causes, DWORD wait, DWORD flags) { return E_HANDLE; }
EXPORT HRESULT WINAPI NdfRepairIncident(incident handle, void *repair, DWORD wait) { return E_HANDLE; }
EXPORT HRESULT WINAPI NdfCancelIncident(incident handle) { return E_HANDLE; }
EXPORT HRESULT WINAPI NdfGetTraceFile(incident handle, LPCWSTR *path) { return E_HANDLE; }
EXPORT HRESULT WINAPI NdfCloseIncident(incident handle) { return handle ? E_HANDLE : S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
