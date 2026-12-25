/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* wlanapi.dll: the wireless service, on a machine whose network the host looks after. A program finds no wireless interface to manage, as on
   a computer without a card, and falls back on what iphlpapi.dll says about the connection. */
#include <windows.h>

#define EXPORT __declspec(dllexport)
#define TAG 0x6e616c77

typedef struct {
	DWORD tag, sources;
} client;

/* Lists begin with how many there are and the place of the current one. */
typedef struct {
	DWORD count, index;
} list;

EXPORT PVOID WINAPI WlanAllocateMemory(DWORD size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
EXPORT VOID WINAPI WlanFreeMemory(PVOID memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

static BOOL known(HANDLE handle) { return handle && handle != INVALID_HANDLE_VALUE && ((client *)handle)->tag == TAG; }

static DWORD empty_list(HANDLE handle, void **out)
{
	if (!out)
		return ERROR_INVALID_PARAMETER;
	if (!known(handle))
		return ERROR_INVALID_HANDLE;
	return (*out = WlanAllocateMemory(sizeof(list))) ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
}

static DWORD no_interface(HANDLE handle, const GUID *adapter)
{
	return !adapter ? ERROR_INVALID_PARAMETER : !known(handle) ? ERROR_INVALID_HANDLE : ERROR_NOT_FOUND;
}

EXPORT DWORD WINAPI WlanOpenHandle(DWORD version, PVOID reserved, PDWORD negotiated, PHANDLE out)
{
	client *made;
	if (!negotiated || !out || reserved)
		return ERROR_INVALID_PARAMETER;
	if (LOWORD(version) != 1 && LOWORD(version) != 2)
		return ERROR_NOT_SUPPORTED;
	if (!(made = WlanAllocateMemory(sizeof *made)))
		return ERROR_NOT_ENOUGH_MEMORY;
	made->tag = TAG;
	*negotiated = LOWORD(version);
	*out = made;
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI WlanCloseHandle(HANDLE handle, PVOID reserved)
{
	if (reserved)
		return ERROR_INVALID_PARAMETER;
	if (!known(handle))
		return ERROR_INVALID_HANDLE;
	((client *)handle)->tag = 0;
	WlanFreeMemory(handle);
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI WlanEnumInterfaces(HANDLE handle, PVOID reserved, void **out) { return reserved ? ERROR_INVALID_PARAMETER : empty_list(handle, out); }
EXPORT DWORD WINAPI WlanGetFilterList(HANDLE handle, int kind, PVOID reserved, void **out) { return empty_list(handle, out); }

EXPORT DWORD WINAPI WlanRegisterNotification(HANDLE handle, DWORD sources, BOOL once, void *callback, PVOID context, PVOID reserved, PDWORD before)
{
	if (!known(handle))
		return ERROR_INVALID_HANDLE;
	if (before)
		*before = ((client *)handle)->sources;
	((client *)handle)->sources = sources;
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI WlanRegisterDeviceServiceNotification(HANDLE handle, void *services) { return known(handle) ? ERROR_SUCCESS : ERROR_INVALID_HANDLE; }

EXPORT DWORD WINAPI WlanReasonCodeToString(DWORD reason, DWORD size, WCHAR *text, PVOID reserved)
{
	const WCHAR *const said = reason ? L"The specific network is not available." : L"The operation succeeds.";
	if (!text || !size || reserved)
		return ERROR_INVALID_PARAMETER;
	lstrcpynW(text, said, size);
	return ERROR_SUCCESS;
}

/* The functions that name an interface. */
#define WITH_INTERFACE(name, ...) EXPORT DWORD WINAPI name(HANDLE handle, const GUID *adapter, __VA_ARGS__) { return no_interface(handle, adapter); }
WITH_INTERFACE(WlanConnect, void *parameters, PVOID reserved)
WITH_INTERFACE(WlanConnect2, void *parameters, PVOID reserved)
WITH_INTERFACE(WlanDisconnect, PVOID reserved)
WITH_INTERFACE(WlanScan, void *network, void *data, PVOID reserved)
WITH_INTERFACE(WlanQueryInterface, int code, PVOID reserved, PDWORD size, PVOID *data, void *kind)
WITH_INTERFACE(WlanSetInterface, int code, DWORD size, void *data, PVOID reserved)
WITH_INTERFACE(WlanGetInterfaceCapability, PVOID reserved, void **out)
WITH_INTERFACE(WlanGetAvailableNetworkList, DWORD flags, PVOID reserved, void **out)
WITH_INTERFACE(WlanGetAvailableNetworkList2, DWORD flags, PVOID reserved, void **out)
WITH_INTERFACE(WlanGetNetworkBssList, void *network, int kind, BOOL secure, PVOID reserved, void **out)
WITH_INTERFACE(WlanGetProfile, LPCWSTR profile, PVOID reserved, LPWSTR *text, DWORD *flags, PDWORD access)
WITH_INTERFACE(WlanGetProfileList, PVOID reserved, void **out)
WITH_INTERFACE(WlanSetProfile, DWORD flags, LPCWSTR text, LPCWSTR security, BOOL overwrite, PVOID reserved, DWORD *reason)
WITH_INTERFACE(WlanSetProfileList, DWORD count, LPCWSTR *profiles, PVOID reserved)
WITH_INTERFACE(WlanSetProfilePosition, LPCWSTR profile, DWORD position, PVOID reserved)
WITH_INTERFACE(WlanDeleteProfile, LPCWSTR profile, PVOID reserved)
WITH_INTERFACE(WlanRenameProfile, LPCWSTR profile, LPCWSTR name, PVOID reserved)
WITH_INTERFACE(WlanSaveTemporaryProfile, LPCWSTR profile, LPCWSTR security, DWORD flags, BOOL overwrite, PVOID reserved)
WITH_INTERFACE(WlanGetProfileCustomUserData, LPCWSTR profile, PVOID reserved, DWORD *size, BYTE **data)
WITH_INTERFACE(WlanSetProfileCustomUserData, LPCWSTR profile, DWORD size, BYTE *data, PVOID reserved)
WITH_INTERFACE(WlanSetProfileEapXmlUserData, LPCWSTR profile, DWORD flags, LPCWSTR text, PVOID reserved)
WITH_INTERFACE(WlanIhvControl, int kind, DWORD given, PVOID in, DWORD room, PVOID out, PDWORD size)
WITH_INTERFACE(WlanDeviceServiceCommand, GUID *service, DWORD code, DWORD given, PVOID in, DWORD room, PVOID out, PDWORD size)
WITH_INTERFACE(WlanGetSupportedDeviceServices, void **out)

/* The settings of the service as a whole. */
#define OF_SERVICE(name, ...) EXPORT DWORD WINAPI name(HANDLE handle, __VA_ARGS__) { return known(handle) ? ERROR_NOT_SUPPORTED : ERROR_INVALID_HANDLE; }
OF_SERVICE(WlanQueryAutoConfigParameter, int code, PVOID reserved, PDWORD size, PVOID *data, void *kind)
OF_SERVICE(WlanSetAutoConfigParameter, int code, DWORD size, void *data, PVOID reserved)
OF_SERVICE(WlanSetFilterList, int kind, void *networks, PVOID reserved)
OF_SERVICE(WlanSetPsdIEDataList, LPCWSTR format, void *data, PVOID reserved)
OF_SERVICE(WlanExtractPsdIEDataList, DWORD size, BYTE *data, LPCWSTR format, PVOID reserved, void **out)
OF_SERVICE(WlanGetSecuritySettings, int object, void *kind, LPWSTR *descriptor, PDWORD access)
OF_SERVICE(WlanSetSecuritySettings, int object, LPCWSTR descriptor)
OF_SERVICE(WlanHostedNetworkInitSettings, void *reason, PVOID reserved)
OF_SERVICE(WlanHostedNetworkQueryProperty, int code, PDWORD size, PVOID *data, void *kind, PVOID reserved)
OF_SERVICE(WlanHostedNetworkSetProperty, int code, DWORD size, PVOID data, void *reason, PVOID reserved)
OF_SERVICE(WlanHostedNetworkQueryStatus, void **status, PVOID reserved)
OF_SERVICE(WlanHostedNetworkStartUsing, void *reason, PVOID reserved)
OF_SERVICE(WlanHostedNetworkStopUsing, void *reason, PVOID reserved)
OF_SERVICE(WlanHostedNetworkForceStart, void *reason, PVOID reserved)
OF_SERVICE(WlanHostedNetworkForceStop, void *reason, PVOID reserved)
OF_SERVICE(WlanHostedNetworkQuerySecondaryKey, DWORD *size, BYTE **key, BOOL *phrase, BOOL *kept, void *reason, PVOID reserved)
OF_SERVICE(WlanHostedNetworkSetSecondaryKey, DWORD size, BYTE *key, BOOL phrase, BOOL kept, void *reason, PVOID reserved)
OF_SERVICE(WlanHostedNetworkRefreshSecuritySettings, void *reason, PVOID reserved)

/* Wi-Fi Direct, which needs a card as well. */
EXPORT DWORD WINAPI WFDOpenHandle(DWORD version, PDWORD negotiated, PHANDLE out) { return out ? ERROR_NOT_SUPPORTED : ERROR_INVALID_PARAMETER; }
EXPORT DWORD WINAPI WFDCloseHandle(HANDLE handle) { return ERROR_INVALID_HANDLE; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
