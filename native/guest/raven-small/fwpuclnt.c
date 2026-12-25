/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* fwpuclnt.dll: the filters of the network, which the host has its own of. The service that would keep them does not run, and a program that
   wants to block traffic with them is told so rather than left to believe that it did. */
#include "absent.h"

#define FAILS(name, words) ANSWER(DWORD, name, words, EPT_S_NOT_REGISTERED)

typedef struct {
	UINT32 size;
	UINT8 *data;
} blob;

EXPORT void WINAPI FwpmFreeMemory0(void **memory)
{
	if (!memory)
		return;
	if (*memory)
		HeapFree(GetProcessHeap(), 0, *memory);
	*memory = NULL;
}

/* The name filters know a program by is that of its file on its device, in small letters. */
EXPORT DWORD WINAPI FwpmGetAppIdFromFileName0(PCWSTR path, blob **out)
{
	WCHAR drive[3], device[MAX_PATH];
	DWORD length, rest;
	blob *made;
	if (!path || !out)
		return ERROR_INVALID_PARAMETER;
	*out = NULL;
	if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return GetLastError();
	if (!path[0] || path[1] != L':')
		return ERROR_INVALID_NAME;
	drive[0] = path[0];
	drive[1] = L':';
	drive[2] = 0;
	if (!QueryDosDeviceW(drive, device, MAX_PATH))
		return GetLastError();
	length = lstrlenW(device);
	rest = lstrlenW(path + 2) + 1;
	if (!(made = HeapAlloc(GetProcessHeap(), 0, sizeof *made + (length + rest) * sizeof(WCHAR))))
		return ERROR_NOT_ENOUGH_MEMORY;
	made->size = (length + rest) * sizeof(WCHAR);
	made->data = (UINT8 *)(made + 1);
	CopyMemory(made->data, device, length * sizeof(WCHAR));
	CopyMemory((WCHAR *)made->data + length, path + 2, rest * sizeof(WCHAR));
	CharLowerBuffW((WCHAR *)made->data, length + rest - 1);
	*out = made;
	return ERROR_SUCCESS;
}
