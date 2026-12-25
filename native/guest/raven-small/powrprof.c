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

EXPORT BOOLEAN WINAPI ReadPwrScheme(UINT plan, PPOWER_POLICY out)
{
	WCHAR key[64];
	number_name(plan, key);
	if (!out)
		return fail(ERROR_INVALID_PARAMETER);
	if (read_block(key, L"Policies", out, sizeof *out))
		return TRUE;
	if (plan >= ARRAYSIZE(plans))
		return fail(ERROR_FILE_NOT_FOUND);
	ZeroMemory(out, sizeof *out);
	out->user.Revision = out->mach.Revision = 1;
	out->user.MaxSleepAc = out->user.MaxSleepDc = PowerSystemSleeping3;
	out->user.VideoTimeoutAc = plans[plan].screen * 60;
	out->user.VideoTimeoutDc = plans[plan].screen_battery * 60;
	out->user.SpindownTimeoutAc = plans[plan].disk * 60;
	out->user.SpindownTimeoutDc = plans[plan].disk_battery * 60;
	out->user.IdleSensitivityAc = out->user.IdleSensitivityDc = 50;
	out->user.FanThrottleToleranceAc = out->user.FanThrottleToleranceDc = 100;
	out->user.ForcedThrottleAc = out->user.ForcedThrottleDc = 100;
	out->mach.MinSleepAc = out->mach.MinSleepDc = PowerSystemSleeping1;
	out->mach.ReducedLatencySleepAc = out->mach.ReducedLatencySleepDc = PowerSystemSleeping1;
	out->mach.MinThrottleAc = out->mach.MinThrottleDc = 100;
	return TRUE;
}

static UINT active_plan(void)
{
	WCHAR text[16];
	DWORD size = sizeof text;
	UINT plan = 0;
	if (!RegGetValueW(HKEY_CURRENT_USER, PLACE, L"CurrentPowerPolicy", RRF_RT_REG_SZ, NULL, text, &size))
		for (const WCHAR *at = text; *at >= '0' && *at <= '9'; ++at)
			plan = plan * 10 + *at - '0';
	return plan;
}

EXPORT BOOLEAN WINAPI GetActivePwrScheme(PUINT plan)
{
	if (!plan)
		return fail(ERROR_INVALID_PARAMETER);
	*plan = active_plan();
	return TRUE;
}

static BOOL has_plan(UINT plan)
{
	WCHAR key[64];
	HKEY handle;
	number_name(plan, key);
	if (plan < ARRAYSIZE(plans))
		return TRUE;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &handle))
		return FALSE;
	RegCloseKey(handle);
	return TRUE;
}

EXPORT BOOLEAN WINAPI WriteGlobalPwrPolicy(PGLOBAL_POWER_POLICY policy)
{
	return policy ? write_value(PLACE L"\\GlobalPowerPolicy", L"Policies", REG_BINARY, policy, sizeof *policy) : fail(ERROR_INVALID_PARAMETER);
}

EXPORT BOOLEAN WINAPI ReadGlobalPwrPolicy(PGLOBAL_POWER_POLICY out)
{
	if (!out)
		return fail(ERROR_INVALID_PARAMETER);
	if (read_block(PLACE L"\\GlobalPowerPolicy", L"Policies", out, sizeof *out))
		return TRUE;
	ZeroMemory(out, sizeof *out);
	out->user.Revision = out->mach.Revision = 1;
	out->user.PowerButtonAc.Action = out->user.PowerButtonDc.Action = PowerActionShutdownOff;
	out->user.GlobalFlags = EnablePasswordLogon;
	return TRUE;
}

EXPORT BOOLEAN WINAPI SetActivePwrScheme(UINT plan, PGLOBAL_POWER_POLICY global, PPOWER_POLICY policy)
{
	WCHAR text[16], key[64];
	if (!has_plan(plan))
		return fail(ERROR_FILE_NOT_FOUND);
	number_name(plan, key);
	if ((policy && !write_value(key, L"Policies", REG_BINARY, policy, sizeof *policy)) || (global && !WriteGlobalPwrPolicy(global)))
		return FALSE;
	return write_value(PLACE, L"CurrentPowerPolicy", REG_SZ, text, (wsprintfW(text, L"%u", plan) + 1) * sizeof *text);
}

EXPORT BOOLEAN WINAPI WritePwrScheme(PUINT plan, LPWSTR name, LPWSTR description, PPOWER_POLICY policy)
{
	WCHAR key[64];
	if (!plan || !name || !policy)
		return fail(ERROR_INVALID_PARAMETER);
	if (*plan == NEWSCHEME)
		for (*plan = ARRAYSIZE(plans); has_plan(*plan);)
			++*plan;
	number_name(*plan, key);
	return write_value(key, L"Name", REG_SZ, name, (lstrlenW(name) + 1) * sizeof *name) &&
		(!description || write_value(key, L"Description", REG_SZ, description, (lstrlenW(description) + 1) * sizeof *description)) &&
		write_value(key, L"Policies", REG_BINARY, policy, sizeof *policy);
}

EXPORT BOOLEAN WINAPI DeletePwrScheme(UINT plan)
{
	WCHAR key[64];
	number_name(plan, key);
	if (plan == active_plan())
		return fail(ERROR_ACCESS_DENIED);
	const LONG status = RegDeleteTreeW(HKEY_CURRENT_USER, key);
	return !status || fail(status);
}

EXPORT BOOLEAN WINAPI EnumPwrSchemes(PWRSCHEMESENUMPROC tell, LPARAM data)
{
	BOOL any = FALSE;
	if (!tell)
		return fail(ERROR_INVALID_PARAMETER);
	for (UINT plan = 0; has_plan(plan); ++plan) {
		WCHAR key[64], name[256], description[512] = L"";
		DWORD size = sizeof name;
		POWER_POLICY policy;
		number_name(plan, key);
		if (RegGetValueW(HKEY_CURRENT_USER, key, L"Name", RRF_RT_REG_SZ, NULL, name, &size)) {
			if (plan >= ARRAYSIZE(plans))
				continue;
			lstrcpyW(name, plans[plan].name);
		}
		size = sizeof description;
		if (RegGetValueW(HKEY_CURRENT_USER, key, L"Description", RRF_RT_REG_SZ, NULL, description, &size) && plan < ARRAYSIZE(plans))
			lstrcpyW(description, plans[plan].description);
		if (!ReadPwrScheme(plan, &policy))
			continue;
		any = TRUE;
		if (!tell(plan, (lstrlenW(name) + 1) * sizeof *name, name, (lstrlenW(description) + 1) * sizeof *description, description, &policy, data))
			return FALSE;
	}
	return any;
}

EXPORT BOOLEAN WINAPI GetCurrentPowerPolicies(PGLOBAL_POWER_POLICY global, PPOWER_POLICY policy)
{
	return (!global || ReadGlobalPwrPolicy(global)) && (!policy || ReadPwrScheme(active_plan(), policy));
}

EXPORT BOOLEAN WINAPI GetPwrDiskSpindownRange(PUINT most, PUINT least)
{
	if (!most || !least)
		return fail(ERROR_INVALID_PARAMETER);
	*most = 3600;
	*least = 3;
	return TRUE;
}

EXPORT BOOLEAN WINAPI CanUserWritePwrScheme(void) { return TRUE; }
EXPORT BOOLEAN WINAPI ValidatePowerPolicies(PGLOBAL_POWER_POLICY global, PPOWER_POLICY policy) { return TRUE; }

EXPORT BOOLEAN WINAPI ReadProcessorPwrScheme(UINT plan, PMACHINE_PROCESSOR_POWER_POLICY out)
{
	WCHAR key[64];
	number_name(plan, key);
	if (!out)
		return fail(ERROR_INVALID_PARAMETER);
	if (read_block(key, L"Processor", out, sizeof *out))
		return TRUE;
	if (!has_plan(plan))
		return fail(ERROR_FILE_NOT_FOUND);
	ZeroMemory(out, sizeof *out);
	out->Revision = out->ProcessorPolicyAc.Revision = out->ProcessorPolicyDc.Revision = 1;
	return TRUE;
}

EXPORT BOOLEAN WINAPI WriteProcessorPwrScheme(UINT plan, PMACHINE_PROCESSOR_POWER_POLICY policy)
{
	WCHAR key[64];
	number_name(plan, key);
	return policy ? write_value(key, L"Processor", REG_BINARY, policy, sizeof *policy) : fail(ERROR_INVALID_PARAMETER);
}

/* ---- the one plan of the later calls ---- */

/* GUID_TYPICAL_POWER_SAVINGS */
static const GUID balanced = {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
