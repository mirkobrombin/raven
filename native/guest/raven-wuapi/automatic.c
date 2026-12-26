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
