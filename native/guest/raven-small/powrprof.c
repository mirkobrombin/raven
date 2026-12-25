/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* powrprof.dll: a desktop machine on mains power with the balanced plan Windows starts with. The plans of the older calls are the user's own
 * and are kept in the registry; the host decides when the machine sleeps, so none of them changes what it does. */
#define UNICODE
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <powrprof.h>

#define EXPORT __declspec(dllexport)

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

static BOOLEAN fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

LONG WINAPI NtPowerInformation(POWER_INFORMATION_LEVEL level, void *in, ULONG in_size, void *out, ULONG out_size);

EXPORT LONG WINAPI CallNtPowerInformation(POWER_INFORMATION_LEVEL level, void *in, ULONG in_size, void *out, ULONG out_size)
{
	return NtPowerInformation(level, in, in_size, out, out_size);
}

EXPORT BOOLEAN WINAPI GetPwrCapabilities(PSYSTEM_POWER_CAPABILITIES out)
{
	return out ? !NtPowerInformation(SystemPowerCapabilities, NULL, 0, out, sizeof *out) : fail(ERROR_INVALID_PARAMETER);
}

/* A sleep of the computer is the host's to begin. */
EXPORT BOOLEAN WINAPI SetSuspendState(BOOLEAN hibernate, BOOLEAN force, BOOLEAN no_wake) { return fail(ERROR_ACCESS_DENIED); }
EXPORT BOOLEAN WINAPI IsPwrSuspendAllowed(void) { return FALSE; }
EXPORT BOOLEAN WINAPI IsPwrHibernateAllowed(void) { return FALSE; }
EXPORT BOOLEAN WINAPI IsPwrShutdownAllowed(void) { return TRUE; }
EXPORT BOOLEAN WINAPI IsAdminOverrideActive(PADMINISTRATOR_POWER_POLICY policy) { return FALSE; }
EXPORT POWER_PLATFORM_ROLE WINAPI PowerDeterminePlatformRole(void) { return PlatformRoleDesktop; }
EXPORT POWER_PLATFORM_ROLE WINAPI PowerDeterminePlatformRoleEx(ULONG version) { return PlatformRoleDesktop; }

/* ---- the plans of the older calls ---- */

#define PLACE L"Control Panel\\PowerCfg"

typedef struct {
	const WCHAR *name, *description;
	/* minutes until the screen and the disks rest, on mains power and on batteries */
	UINT screen, screen_battery, disk, disk_battery;
} Plan;

static const Plan plans[] = {
	{L"Home/Office Desk", L"This scheme is suited to most home or desktop computers that are left plugged in all the time.", 20, 15, 0, 10},
	{L"Portable/Laptop", L"This scheme is designed for extended battery life for portable computers on the road.", 15, 5, 30, 5},
	{L"Presentation", L"This scheme keeps the monitor on for doing presentations.", 0, 0, 0, 5},
	{L"Always On", L"This scheme keeps the computer running so that it can be accessed from the network.", 20, 15, 0, 30},
	{L"Minimal Power Management", L"This scheme keeps the computer on and optimizes it for high performance.", 15, 5, 0, 15},
	{L"Max Battery", L"This scheme is extremely aggressive for saving power.", 15, 1, 0, 3},
};

static void number_name(UINT plan, WCHAR *out) { wsprintfW(out, PLACE L"\\PowerPolicies\\%u", plan); }

static BOOL read_block(const WCHAR *key, const WCHAR *name, void *out, DWORD size)
{
	DWORD got = size;
	return !RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_BINARY, NULL, out, &got) && got == size;
}

static BOOLEAN write_value(const WCHAR *key, const WCHAR *name, DWORD type, const void *data, DWORD size)
{
	const LONG status = RegSetKeyValueW(HKEY_CURRENT_USER, key, name, type, data, size);
	return !status || fail(status);
}
