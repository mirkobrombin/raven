/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* dhcpcsvc6.dll: the leases of IPv6 addresses. The host asks for them, so the interfaces of the machine have none of their own to show. */
#include <windows.h>

#define EXPORT __declspec(dllexport)

typedef struct {
	ULONG count;
	void *items;
} parameters;

EXPORT VOID WINAPI Dhcpv6CApiInitialize(LPDWORD version)
{
	if (version)
		*version = 1;
}
EXPORT VOID WINAPI Dhcpv6CApiCleanup(void) {}

EXPORT DWORD WINAPI Dhcpv6RequestParams(BOOL again, void *reserved, LPWSTR adapter, void *kind, parameters wanted, BYTE *buffer, LPDWORD size)
{
	return !adapter || !size ? ERROR_INVALID_PARAMETER : ERROR_FILE_NOT_FOUND;
}
EXPORT DWORD WINAPI Dhcpv6RequestPrefix(LPWSTR adapter, void *kind, void *lease, DWORD *wait) { return !adapter || !lease ? ERROR_INVALID_PARAMETER : ERROR_FILE_NOT_FOUND; }
EXPORT DWORD WINAPI Dhcpv6RenewPrefix(LPWSTR adapter, void *kind, void *lease, DWORD *wait, DWORD check)
{
	return !adapter || !lease ? ERROR_INVALID_PARAMETER : ERROR_FILE_NOT_FOUND;
}
EXPORT DWORD WINAPI Dhcpv6ReleasePrefix(LPWSTR adapter, void *kind, void *lease) { return !adapter || !lease ? ERROR_INVALID_PARAMETER : ERROR_FILE_NOT_FOUND; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
