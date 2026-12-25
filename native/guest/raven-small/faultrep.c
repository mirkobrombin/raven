/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* faultrep.dll: tells Microsoft of a program that failed. Nothing leaves this machine. */
#include <windows.h>
#include <errorrep.h>

#define EXPORT __declspec(dllexport)

/* The program goes on to end itself, as when the user declines to send the report. */
EXPORT EFaultRepRetVal WINAPI ReportFault(LPEXCEPTION_POINTERS failure, DWORD options) { return frrvOk; }

static BOOL exclude(HKEY key, LSTATUS status)
{
	if (status)
		SetLastError(status);
	else
		RegCloseKey(key);
	return !status;
}

#define EXCLUSIONS "Software\\Microsoft\\PCHealth\\ErrorReporting\\ExclusionList"

EXPORT BOOL WINAPI AddERExcludedApplicationA(const char *name)
{
	const DWORD on = 1;
	HKEY key;
	if (!name || !*name) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	LSTATUS status = RegCreateKeyExA(HKEY_LOCAL_MACHINE, EXCLUSIONS, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL);
	if (!status && (status = RegSetValueExA(key, name, 0, REG_DWORD, (const BYTE *)&on, sizeof on)))
		RegCloseKey(key);
	return exclude(key, status);
}

EXPORT BOOL WINAPI AddERExcludedApplicationW(const WCHAR *name)
{
	const DWORD on = 1;
	HKEY key;
	if (!name || !*name) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	LSTATUS status = RegCreateKeyExA(HKEY_LOCAL_MACHINE, EXCLUSIONS, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL);
	if (!status && (status = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&on, sizeof on)))
		RegCloseKey(key);
	return exclude(key, status);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
