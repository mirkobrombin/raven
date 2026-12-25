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
