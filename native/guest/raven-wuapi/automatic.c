/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: the automatic updates' settings, whether the system waits for a restart, and the version of the agent. */
#include "wuapi.h"

/* ---- the settings, which stay in the registry ---- */

enum { SETTING_LEVEL, SETTING_DAY, SETTING_TIME, SETTING_RECOMMENDED, SETTING_USERS, SETTING_FEATURED, SETTINGS };

static const struct {
	const WCHAR *name;
	DWORD otherwise, last;
} setting_values[SETTINGS] = {{L"AUOptions", aunlDisabled, aunlScheduledInstallation}, {L"ScheduledInstallDay", ausidEveryDay, ausidEverySaturday},
	{L"ScheduledInstallTime", 3, 23}, {L"IncludeRecommendedUpdates", 1, 1}, {L"ElevateNonAdmins", 1, 1}, {L"EnableFeaturedSoftware", 0, 1}};

typedef struct {
	thing base;
	DWORD values[SETTINGS];
} settings;

static HRESULT WINAPI settings_Refresh(settings *self)
{
	int index;
	for (index = 0; index < SETTINGS; ++index) {
		DWORD size = sizeof self->values[index];
		if (RegGetValueW(HKEY_LOCAL_MACHINE, UPDATE_KEY L"\\Auto Update", setting_values[index].name, RRF_RT_REG_DWORD, NULL, &self->values[index], &size) ||
			self->values[index] > setting_values[index].last)
			self->values[index] = setting_values[index].otherwise;
	}
	return S_OK;
}

static HRESULT WINAPI settings_Save(settings *self)
{
	LSTATUS status = ERROR_SUCCESS;
	int index;
	for (index = 0; !status && index < SETTINGS; ++index)
		status = RegSetKeyValueW(HKEY_LOCAL_MACHINE, UPDATE_KEY L"\\Auto Update", setting_values[index].name, REG_DWORD, &self->values[index],
			sizeof self->values[index]);
	return HRESULT_FROM_WIN32(status);
}

static HRESULT give_number(const settings *self, int which, LONG *out) { return out ? (*out = (LONG)self->values[which], S_OK) : E_POINTER; }
static HRESULT keep_number(settings *self, int which, LONG value)
{
	return value < 0 || (DWORD)value > setting_values[which].last ? E_INVALIDARG : (self->values[which] = (DWORD)value, S_OK);
}
static HRESULT give_flag(const settings *self, int which, VARIANT_BOOL *out)
{
	return out ? (*out = self->values[which] ? VARIANT_TRUE : VARIANT_FALSE, S_OK) : E_POINTER;
}

static HRESULT WINAPI settings_get_NotificationLevel(settings *self, LONG *out) { return give_number(self, SETTING_LEVEL, out); }
static HRESULT WINAPI settings_put_NotificationLevel(settings *self, LONG value) { return keep_number(self, SETTING_LEVEL, value); }
static HRESULT WINAPI settings_get_ReadOnly(settings *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_FALSE, S_OK) : E_POINTER; }
static HRESULT WINAPI settings_get_ScheduledInstallationDay(settings *self, LONG *out) { return give_number(self, SETTING_DAY, out); }
static HRESULT WINAPI settings_put_ScheduledInstallationDay(settings *self, LONG value) { return keep_number(self, SETTING_DAY, value); }
static HRESULT WINAPI settings_get_ScheduledInstallationTime(settings *self, LONG *out) { return give_number(self, SETTING_TIME, out); }
static HRESULT WINAPI settings_put_ScheduledInstallationTime(settings *self, LONG value) { return keep_number(self, SETTING_TIME, value); }
static HRESULT WINAPI settings_get_IncludeRecommendedUpdates(settings *self, VARIANT_BOOL *out) { return give_flag(self, SETTING_RECOMMENDED, out); }
static HRESULT WINAPI settings_put_IncludeRecommendedUpdates(settings *self, VARIANT_BOOL value) { return keep_number(self, SETTING_RECOMMENDED, value != 0); }
static HRESULT WINAPI settings_CheckPermission(settings *self, LONG user, LONG permission, VARIANT_BOOL *out) { return out ? (*out = VARIANT_TRUE, S_OK) : E_POINTER; }
static HRESULT WINAPI settings_get_NonAdministratorsElevated(settings *self, VARIANT_BOOL *out) { return give_flag(self, SETTING_USERS, out); }
static HRESULT WINAPI settings_put_NonAdministratorsElevated(settings *self, VARIANT_BOOL value) { return keep_number(self, SETTING_USERS, value != 0); }
static HRESULT WINAPI settings_get_FeaturedUpdatesEnabled(settings *self, VARIANT_BOOL *out) { return give_flag(self, SETTING_FEATURED, out); }
static HRESULT WINAPI settings_put_FeaturedUpdatesEnabled(settings *self, VARIANT_BOOL value) { return keep_number(self, SETTING_FEATURED, value != 0); }

/* No policy requires anything, so ReadOnly and Required are both answered no. */
static const void *const settings_methods[] = {BASE, (void *)settings_get_NotificationLevel, (void *)settings_put_NotificationLevel,
	(void *)settings_get_ReadOnly, (void *)settings_get_ReadOnly, (void *)settings_get_ScheduledInstallationDay,
	(void *)settings_put_ScheduledInstallationDay, (void *)settings_get_ScheduledInstallationTime, (void *)settings_put_ScheduledInstallationTime,
	(void *)settings_Refresh, (void *)settings_Save, (void *)settings_get_IncludeRecommendedUpdates, (void *)settings_put_IncludeRecommendedUpdates,
	(void *)settings_CheckPermission, (void *)settings_get_NonAdministratorsElevated, (void *)settings_put_NonAdministratorsElevated,
	(void *)settings_get_FeaturedUpdatesEnabled, (void *)settings_put_FeaturedUpdatesEnabled};
static const thing_kind settings_kind = {{&IID_IAutomaticUpdatesSettings, &IID_IAutomaticUpdatesSettings2, &IID_IAutomaticUpdatesSettings3}, settings_members,
	ARRAYSIZE(settings_members), NULL, .type = L"IAutomaticUpdatesSettings3"};

/* ---- when it last looked ---- */

/* It never did, which an empty date says. */
static HRESULT WINAPI automatic_results_never(thing *self, VARIANT *out) { return out ? (VariantInit(out), S_OK) : E_POINTER; }

static const void *const automatic_results_methods[] = {BASE, (void *)automatic_results_never, (void *)automatic_results_never};
static const thing_kind automatic_results_kind = {{&IID_IAutomaticUpdatesResults}, automatic_results_members, ARRAYSIZE(automatic_results_members), NULL,
	.type = L"IAutomaticUpdatesResults"};

/* ---- the automatic updates ---- */

static HRESULT WINAPI automatic_done(thing *self) { return S_OK; }
static HRESULT WINAPI automatic_ShowSettingsDialog(thing *self) { return WU_E_NOT_SUPPORTED; }

static HRESULT WINAPI automatic_get_Settings(thing *self, IDispatch **out)
{
	settings *made;
	if (!out)
		return E_POINTER;
	made = thing_new(sizeof *made, settings_methods, &settings_kind);
	if (made)
		settings_Refresh(made);
	return give_new(made, out);
}

static HRESULT WINAPI automatic_get_ServiceEnabled(thing *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_TRUE, S_OK) : E_POINTER; }

static HRESULT WINAPI automatic_get_Results(thing *self, IDispatch **out)
{
	return out ? give_new(thing_new(sizeof(thing), automatic_results_methods, &automatic_results_kind), out) : E_POINTER;
}

static const void *const automatic_methods[] = {BASE, (void *)automatic_done, (void *)automatic_done, (void *)automatic_done, (void *)automatic_ShowSettingsDialog,
	(void *)automatic_get_Settings, (void *)automatic_get_ServiceEnabled, (void *)automatic_done, (void *)automatic_get_Results};
static const thing_kind automatic_kind = {{&IID_IAutomaticUpdates, &IID_IAutomaticUpdates2}, automatic_members, ARRAYSIZE(automatic_members), NULL,
	.type = L"IAutomaticUpdates2"};

HRESULT automatic_create(IDispatch **out) { return give_new(thing_new(sizeof(thing), automatic_methods, &automatic_kind), out); }

/* ---- the system ---- */

static HRESULT WINAPI system_get_OemHardwareSupportLink(thing *self, BSTR *out) { return out ? give_text(out, L"") : E_POINTER; }
static HRESULT WINAPI system_get_RebootRequired(thing *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_FALSE, S_OK) : E_POINTER; }

static const void *const system_methods[] = {BASE, (void *)system_get_OemHardwareSupportLink, (void *)system_get_RebootRequired};
static const thing_kind system_kind = {{&IID_ISystemInformation}, system_members, ARRAYSIZE(system_members), NULL, .type = L"ISystemInformation"};

HRESULT system_create(IDispatch **out) { return give_new(thing_new(sizeof(thing), system_methods, &system_kind), out); }

/* ---- the agent ---- */

static HRESULT WINAPI agent_GetInfo(thing *self, VARIANT asked, VARIANT *out)
{
	const VARIANT *const name = asked.vt == (VT_BYREF | VT_VARIANT) ? asked.pvarVal : &asked;
	BOOL major;
	if (!out)
		return E_POINTER;
	VariantInit(out);
	if (name->vt != VT_BSTR || !name->bstrVal)
		return E_INVALIDARG;
	major = !lstrcmpiW(name->bstrVal, L"ApiMajorVersion");
	if (major || !lstrcmpiW(name->bstrVal, L"ApiMinorVersion")) {
		out->vt = VT_I4;
		out->lVal = major ? 8 : 0;
		return S_OK;
	}
	if (lstrcmpiW(name->bstrVal, L"ProductVersionString"))
		return E_INVALIDARG;
	out->bstrVal = SysAllocString(L"10.0.19045.5247");
	out->vt = out->bstrVal ? VT_BSTR : VT_EMPTY;
	return out->bstrVal ? S_OK : E_OUTOFMEMORY;
}

static const void *const agent_methods[] = {BASE, (void *)agent_GetInfo};
static const thing_kind agent_kind = {{&IID_IWindowsUpdateAgentInfo}, agent_members, ARRAYSIZE(agent_members), NULL, .type = L"IWindowsUpdateAgentInfo"};

HRESULT agent_create(IDispatch **out) { return give_new(thing_new(sizeof(thing), agent_methods, &agent_kind), out); }
