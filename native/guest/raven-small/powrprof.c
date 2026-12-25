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

/* The groups of settings with those that programs read, and what each is with mains power and with batteries. */
static const struct {
	GUID group, setting;
	const WCHAR *group_name, *name;
	DWORD mains, battery;
} settings[] = {
	{{0x7516b95f, 0xf776, 0x4464, {0x8c, 0x53, 0x06, 0x16, 0x7f, 0x40, 0xcc, 0x99}}, {0x3c0bc021, 0xc8a8, 0x4e07, {0xa9, 0x73, 0x6b, 0x14, 0xcb, 0xcb, 0x2b, 0x7e}},
		L"Display", L"Turn off display after", 600, 300},
	{{0x238c9fa8, 0x0aad, 0x41ed, {0x83, 0xf4, 0x97, 0xbe, 0x24, 0x2c, 0x8f, 0x20}}, {0x29f6c1db, 0x86da, 0x48c5, {0x9f, 0xdb, 0xf2, 0xb6, 0x7b, 0x1f, 0x44, 0xda}},
		L"Sleep", L"Sleep after", 0, 0},
	{{0x0012ee47, 0x9041, 0x4b5d, {0x9b, 0x77, 0x53, 0x5f, 0xba, 0x8b, 0x14, 0x42}}, {0x6738e2c4, 0xe8a5, 0x4a42, {0xb1, 0x6a, 0xe0, 0x40, 0xe7, 0x69, 0x75, 0x6e}},
		L"Hard disk", L"Turn off hard disk after", 1200, 600},
	{{0x54533251, 0x82be, 0x4824, {0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00}}, {0x893dee8e, 0x2bef, 0x41e0, {0x89, 0xc6, 0xb5, 0x5d, 0x09, 0x29, 0x96, 0x4c}},
		L"Processor power management", L"Minimum processor state", 5, 5},
	{{0x54533251, 0x82be, 0x4824, {0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00}}, {0xbc5038f7, 0x23e0, 0x4960, {0x96, 0xda, 0x33, 0xab, 0xaf, 0x59, 0x35, 0xec}},
		L"Processor power management", L"Maximum processor state", 100, 100},
};

static int find_setting(const GUID *plan, const GUID *group, const GUID *setting)
{
	if (plan && !IsEqualGUID(plan, &balanced))
		return -1;
	for (int at = 0; setting && at < ARRAYSIZE(settings); ++at)
		if (IsEqualGUID(setting, &settings[at].setting) && (!group || IsEqualGUID(group, &settings[at].group)))
			return at;
	return -1;
}

EXPORT DWORD WINAPI PowerGetActiveScheme(HKEY root, GUID **out)
{
	if (!out)
		return ERROR_INVALID_PARAMETER;
	if (!(*out = LocalAlloc(LMEM_FIXED, sizeof **out)))
		return ERROR_NOT_ENOUGH_MEMORY;
	**out = balanced;
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI PowerSetActiveScheme(HKEY root, const GUID *plan)
{
	return !plan ? ERROR_INVALID_PARAMETER : IsEqualGUID(plan, &balanced) ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
}

static DWORD give(const void *data, DWORD size, void *out, DWORD *room)
{
	if (!room)
		return ERROR_INVALID_PARAMETER;
	const DWORD had = *room;
	*room = size;
	if (!out)
		return ERROR_SUCCESS;
	if (had < size)
		return ERROR_MORE_DATA;
	CopyMemory(out, data, size);
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI PowerReadFriendlyName(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, UCHAR *out, DWORD *size)
{
	const WCHAR *name = NULL;
	if (setting) {
		const int at = find_setting(plan, group, setting);
		name = at < 0 ? NULL : settings[at].name;
	} else if (group) {
		for (int at = 0; !name && at < ARRAYSIZE(settings); ++at)
			if (IsEqualGUID(group, &settings[at].group))
				name = settings[at].group_name;
	} else if (plan && IsEqualGUID(plan, &balanced)) {
		name = L"Balanced";
	}
	return name ? give(name, (lstrlenW(name) + 1) * sizeof *name, out, size) : ERROR_FILE_NOT_FOUND;
}

EXPORT DWORD WINAPI PowerReadDescription(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, UCHAR *out, DWORD *size)
{
	return PowerReadFriendlyName(root, plan, group, setting, out, size);
}

static DWORD read_setting(const GUID *plan, const GUID *group, const GUID *setting, BOOL battery, DWORD *type, void *out, DWORD *size)
{
	const int at = find_setting(plan, group, setting);
	if (at < 0)
		return ERROR_FILE_NOT_FOUND;
	if (type)
		*type = REG_DWORD;
	return give(battery ? &settings[at].battery : &settings[at].mains, sizeof(DWORD), out, size);
}

EXPORT DWORD WINAPI PowerReadACValue(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, DWORD *type, BYTE *out, DWORD *size)
{
	return read_setting(plan, group, setting, FALSE, type, out, size);
}

EXPORT DWORD WINAPI PowerReadDCValue(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, DWORD *type, BYTE *out, DWORD *size)
{
	return read_setting(plan, group, setting, TRUE, type, out, size);
}

EXPORT DWORD WINAPI PowerReadACValueIndex(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, DWORD *out)
{
	DWORD size = sizeof *out;
	return out ? read_setting(plan, group, setting, FALSE, NULL, out, &size) : ERROR_INVALID_PARAMETER;
}

EXPORT DWORD WINAPI PowerReadDCValueIndex(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, DWORD *out)
{
	DWORD size = sizeof *out;
	return out ? read_setting(plan, group, setting, TRUE, NULL, out, &size) : ERROR_INVALID_PARAMETER;
}

/* The settings are the host's to change. */
EXPORT DWORD WINAPI PowerWriteACValueIndex(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, DWORD value)
{
	return plan ? find_setting(plan, group, setting) < 0 ? ERROR_FILE_NOT_FOUND : ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
}

EXPORT DWORD WINAPI PowerWriteDCValueIndex(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, DWORD value)
{
	return PowerWriteACValueIndex(root, plan, group, setting, value);
}

EXPORT DWORD WINAPI PowerEnumerate(HKEY root, const GUID *plan, const GUID *group, POWER_DATA_ACCESSOR what, ULONG index, UCHAR *out, DWORD *size)
{
	ULONG seen = 0;
	switch (what) {
	case ACCESS_SCHEME:
		return index ? ERROR_NO_MORE_ITEMS : give(&balanced, sizeof balanced, out, size);
	case ACCESS_SUBGROUP:
		for (int at = 0; at < ARRAYSIZE(settings); ++at)
			if ((!at || !IsEqualGUID(&settings[at].group, &settings[at - 1].group)) && seen++ == index)
				return give(&settings[at].group, sizeof(GUID), out, size);
		return ERROR_NO_MORE_ITEMS;
	case ACCESS_INDIVIDUAL_SETTING:
		for (int at = 0; at < ARRAYSIZE(settings); ++at)
			if (group && IsEqualGUID(group, &settings[at].group) && seen++ == index)
				return give(&settings[at].setting, sizeof(GUID), out, size);
		return ERROR_NO_MORE_ITEMS;
	default:
		return ERROR_INVALID_PARAMETER;
	}
}

/* No plan is made here, so there is none to copy to, to take away or to restore. */
EXPORT DWORD WINAPI PowerDuplicateScheme(HKEY root, const GUID *plan, GUID **out) { return ERROR_ACCESS_DENIED; }
EXPORT DWORD WINAPI PowerDeleteScheme(HKEY root, const GUID *plan) { return ERROR_ACCESS_DENIED; }
EXPORT DWORD WINAPI PowerImportPowerScheme(HKEY root, LPCWSTR file, GUID **out) { return ERROR_ACCESS_DENIED; }
EXPORT DWORD WINAPI PowerRestoreDefaultPowerSchemes(void) { return ERROR_SUCCESS; }
EXPORT DWORD WINAPI PowerSettingAccessCheck(POWER_DATA_ACCESSOR what, const GUID *setting) { return ERROR_SUCCESS; }
EXPORT DWORD WINAPI PowerWriteFriendlyName(HKEY root, const GUID *plan, const GUID *group, const GUID *setting, UCHAR *data, DWORD size) { return ERROR_ACCESS_DENIED; }

/* ---- word of what changes ---- */

/* Each registration is a block the caller gives back: no setting changes and the machine never sleeps while a program runs. */
static DWORD registered(void **out)
{
	if (!(*out = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(void *))))
		return ERROR_NOT_ENOUGH_MEMORY;
	*(void **)*out = (void *)&balanced;
	return ERROR_SUCCESS;
}

static DWORD unregistered(void *handle)
{
	if (IsBadReadPtr(handle, sizeof(void *)) || *(void **)handle != &balanced)
		return ERROR_INVALID_HANDLE;
	*(void **)handle = NULL;
	HeapFree(GetProcessHeap(), 0, handle);
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI PowerSettingRegisterNotification(const GUID *setting, DWORD flags, HANDLE recipient, HPOWERNOTIFY *out)
{
	return setting && recipient && out ? registered((void **)out) : ERROR_INVALID_PARAMETER;
}

EXPORT DWORD WINAPI PowerSettingUnregisterNotification(HPOWERNOTIFY handle) { return unregistered(handle); }

EXPORT DWORD WINAPI PowerRegisterSuspendResumeNotification(DWORD flags, HANDLE recipient, HPOWERNOTIFY *out)
{
	return recipient && out ? registered((void **)out) : ERROR_INVALID_PARAMETER;
}

EXPORT DWORD WINAPI PowerUnregisterSuspendResumeNotification(HPOWERNOTIFY handle) { return unregistered(handle); }

/* The power mode the person chose, balanced here: the routine is told it when it is registered, and no change follows. */
EXPORT HRESULT WINAPI PowerRegisterForEffectivePowerModeNotifications(ULONG version, EFFECTIVE_POWER_MODE_CALLBACK *tell, void *context, void **out)
{
	if (!version || version > 2 || !tell || !out)
		return E_INVALIDARG;
	if (registered(out))
		return E_OUTOFMEMORY;
	tell(EffectivePowerModeBalanced, context);
	return S_OK;
}

EXPORT HRESULT WINAPI PowerUnregisterFromEffectivePowerModeNotifications(void *handle) { return HRESULT_FROM_WIN32(unregistered(handle)); }
