/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* newdev.dll: drivers for devices. A driver package is put in the driver store, where setups expect to find it; the devices themselves are the
   host's, which has its own drivers for them. */
#include <windows.h>
#include <setupapi.h>

#define EXPORT __declspec(dllexport)

static BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static BOOL store(const WCHAR *inf)
{
	WCHAR path[MAX_PATH], folder[MAX_PATH], *name;
	if (!inf || !*inf)
		return fail(ERROR_INVALID_PARAMETER);
	if (!GetFullPathNameW(inf, MAX_PATH, path, &name) || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return fail(ERROR_FILE_NOT_FOUND);
	lstrcpyW(folder, path);
	folder[name - path] = 0;
	/* One that is there already is as good. */
	return SetupCopyOEMInfW(path, folder, SPOST_PATH, 0, NULL, 0, NULL, NULL) || GetLastError() == ERROR_FILE_EXISTS;
}

static WCHAR *widened(const char *text, WCHAR *wide) { return text && MultiByteToWideChar(CP_ACP, 0, text, -1, wide, MAX_PATH) ? wide : NULL; }

EXPORT BOOL WINAPI DiInstallDriverW(HWND parent, LPCWSTR inf, DWORD flags, PBOOL restart)
{
	if (restart)
		*restart = FALSE;
	return store(inf);
}

EXPORT BOOL WINAPI DiInstallDriverA(HWND parent, LPCSTR inf, DWORD flags, PBOOL restart)
{
	WCHAR wide[MAX_PATH];
	return DiInstallDriverW(parent, widened(inf, wide), flags, restart);
}

EXPORT BOOL WINAPI DiUninstallDriverW(HWND parent, LPCWSTR inf, DWORD flags, PBOOL restart)
{
	const WCHAR *name = inf;
	if (restart)
		*restart = FALSE;
	for (const WCHAR *at = inf; at && *at; ++at)
		if (*at == L'\\' || *at == L'/')
			name = at + 1;
	return name && *name ? SetupUninstallOEMInfW(name, SUOI_FORCEDELETE, NULL) : fail(ERROR_INVALID_PARAMETER);
}

EXPORT BOOL WINAPI DiUninstallDriverA(HWND parent, LPCSTR inf, DWORD flags, PBOOL restart)
{
	WCHAR wide[MAX_PATH];
	return DiUninstallDriverW(parent, widened(inf, wide), flags, restart);
}

/* Whether a device present here names this hardware. */
static BOOL present(const WCHAR *hardware)
{
	const HDEVINFO devices = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
	SP_DEVINFO_DATA device = {sizeof device};
	BOOL found = FALSE;
	if (devices == INVALID_HANDLE_VALUE)
		return FALSE;
	for (DWORD index = 0; !found && SetupDiEnumDeviceInfo(devices, index, &device); ++index)
		for (DWORD kind = SPDRP_HARDWAREID; !found && kind <= SPDRP_COMPATIBLEIDS; ++kind) {
			WCHAR names[1024];
			if (!SetupDiGetDeviceRegistryPropertyW(devices, &device, kind, NULL, (BYTE *)names, sizeof names - 2 * sizeof(WCHAR), NULL))
				continue;
			names[ARRAYSIZE(names) - 2] = names[ARRAYSIZE(names) - 1] = 0;
			for (const WCHAR *name = names; *name && !found; name += lstrlenW(name) + 1)
				found = !lstrcmpiW(name, hardware);
		}
	SetupDiDestroyDeviceInfoList(devices);
	return found;
}

EXPORT BOOL WINAPI UpdateDriverForPlugAndPlayDevicesW(HWND parent, LPCWSTR hardware, LPCWSTR inf, DWORD flags, PBOOL restart)
{
	if (restart)
		*restart = FALSE;
	if (!hardware || !*hardware || (flags & ~(DWORD)7))
		return fail(ERROR_INVALID_PARAMETER);
	if (!inf || GetFileAttributesW(inf) == INVALID_FILE_ATTRIBUTES)
		return fail(ERROR_FILE_NOT_FOUND);
	return present(hardware) ? store(inf) : fail(ERROR_NO_SUCH_DEVINST);
}

EXPORT BOOL WINAPI UpdateDriverForPlugAndPlayDevicesA(HWND parent, LPCSTR hardware, LPCSTR inf, DWORD flags, PBOOL restart)
{
	WCHAR wide_hardware[MAX_PATH], wide_inf[MAX_PATH];
	return UpdateDriverForPlugAndPlayDevicesW(parent, widened(hardware, wide_hardware), widened(inf, wide_inf), flags, restart);
}

/* The device works with the host's driver already, so there is nothing to put in its place or take back. */
EXPORT BOOL WINAPI DiInstallDevice(HWND parent, HDEVINFO devices, PSP_DEVINFO_DATA device, PSP_DRVINFO_DATA_W driver, DWORD flags, PBOOL restart)
{
	if (restart)
		*restart = FALSE;
	return devices && device ? TRUE : fail(ERROR_INVALID_PARAMETER);
}
EXPORT BOOL WINAPI DiUninstallDevice(HWND parent, HDEVINFO devices, PSP_DEVINFO_DATA device, DWORD flags, PBOOL restart)
{
	if (restart)
		*restart = FALSE;
	return devices && device ? SetupDiRemoveDevice(devices, device) : fail(ERROR_INVALID_PARAMETER);
}
EXPORT BOOL WINAPI DiShowUpdateDevice(HWND parent, HDEVINFO devices, PSP_DEVINFO_DATA device, DWORD flags, PBOOL restart) { return fail(ERROR_CANCELLED); }
EXPORT BOOL WINAPI DiRollbackDriver(HDEVINFO devices, PSP_DEVINFO_DATA device, HWND parent, DWORD flags, PBOOL restart) { return fail(ERROR_NO_MORE_ITEMS); }
EXPORT BOOL WINAPI InstallSelectedDriver(HWND parent, HDEVINFO devices, LPCWSTR reserved, BOOL backup, PDWORD restart)
{
	if (restart)
		*restart = 0;
	return devices ? TRUE : fail(ERROR_INVALID_PARAMETER);
}
EXPORT BOOL WINAPI InstallNewDevice(HWND parent, GUID *kind, PDWORD restart) { return fail(ERROR_CANCELLED); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
