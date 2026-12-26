/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the system's libraries answer to a setup that asks their version: their own numbers, with the build of the system. */
#pragma once
#include <windows.h>
#include <shlwapi.h>

static inline HRESULT tell_library_version(DLLVERSIONINFO *info, WORD major, WORD minor, DWORD platform)
{
	typedef LONG (WINAPI *ask_version)(OSVERSIONINFOW *);
	OSVERSIONINFOW system;
	if (!info || (info->cbSize != sizeof(DLLVERSIONINFO) && info->cbSize != sizeof(DLLVERSIONINFO2)))
		return E_INVALIDARG;
	system.dwOSVersionInfoSize = sizeof system;
	system.dwBuildNumber = 0;
	const ask_version version = (ask_version)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
	if (version)
		version(&system);
	info->dwMajorVersion = major;
	info->dwMinorVersion = minor;
	info->dwBuildNumber = system.dwBuildNumber;
	info->dwPlatformID = platform;
	if (info->cbSize == sizeof(DLLVERSIONINFO2)) {
		DLLVERSIONINFO2 *const whole = (DLLVERSIONINFO2 *)info;
		whole->dwFlags = 0;
		whole->ullVersion = MAKEDLLVERULL(major, minor, system.dwBuildNumber, 1);
	}
	return S_OK;
}
