/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: the security of a connection and the privileges a script turns on for it. The instrumentation runs in the
 * process of the script, so the levels are kept and told again, and a privilege is one of the process. */
#include "wbemdisp.h"

static const WCHAR *const names[] = {NULL, L"SeCreateTokenPrivilege", L"SeAssignPrimaryTokenPrivilege", L"SeLockMemoryPrivilege", L"SeIncreaseQuotaPrivilege",
	L"SeMachineAccountPrivilege", L"SeTcbPrivilege", L"SeSecurityPrivilege", L"SeTakeOwnershipPrivilege", L"SeLoadDriverPrivilege", L"SeSystemProfilePrivilege",
	L"SeSystemtimePrivilege", L"SeProfileSingleProcessPrivilege", L"SeIncreaseBasePriorityPrivilege", L"SeCreatePagefilePrivilege", L"SeCreatePermanentPrivilege",
	L"SeBackupPrivilege", L"SeRestorePrivilege", L"SeShutdownPrivilege", L"SeDebugPrivilege", L"SeAuditPrivilege", L"SeSystemEnvironmentPrivilege",
	L"SeChangeNotifyPrivilege", L"SeRemoteShutdownPrivilege", L"SeUndockPrivilege", L"SeSyncAgentPrivilege", L"SeEnableDelegationPrivilege",
	L"SeManageVolumePrivilege"};

/* ---- one privilege ---- */

typedef struct {
	thing base;
	LONG number;
	BOOL enabled;
} privilege;

static BOOL turn(privilege *self, BOOL on)
{
	TOKEN_PRIVILEGES wanted = {1};
	HANDLE token;
	BOOL done = FALSE;
	self->enabled = on;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
		return FALSE;
	wanted.Privileges[0].Attributes = on ? SE_PRIVILEGE_ENABLED : 0;
	if (LookupPrivilegeValueW(NULL, names[self->number], &wanted.Privileges[0].Luid))
		done = AdjustTokenPrivileges(token, FALSE, &wanted, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
	CloseHandle(token);
	return done;
}

static HRESULT WINAPI privilege_get_IsEnabled(privilege *self, VARIANT_BOOL *out) { return *out = self->enabled ? VARIANT_TRUE : VARIANT_FALSE, S_OK; }
static HRESULT WINAPI privilege_put_IsEnabled(privilege *self, VARIANT_BOOL on) { return turn(self, on != VARIANT_FALSE), S_OK; }
static HRESULT WINAPI privilege_get_Name(privilege *self, BSTR *out) { return give_text(out, names[self->number]); }

static HRESULT WINAPI privilege_get_DisplayName(privilege *self, BSTR *out)
{
	WCHAR text[200];
	DWORD size = ARRAYSIZE(text), language;
	return give_text(out, LookupPrivilegeDisplayNameW(NULL, names[self->number], text, &size, &language) ? text : names[self->number]);
}

static HRESULT WINAPI privilege_get_Identifier(privilege *self, LONG *out) { return *out = self->number, S_OK; }

static const void *const privilege_methods[] = {BASE, privilege_get_IsEnabled, privilege_put_IsEnabled, privilege_get_Name, privilege_get_DisplayName,
	privilege_get_Identifier};
static const member privilege_members[] = {{L"IsEnabled", 7, GET, "", 'b', 0, DISPID_VALUE}, {L"IsEnabled", 8, PUT, "b", 0, 0, DISPID_VALUE}, {L"Name", 9, GET, "", 's', 0, 1},
	{L"DisplayName", 10, GET, "", 's', 0, 2}, {L"Identifier", 11, GET, "", 'l', 0, 3}};
static const thing_kind privilege_kind = KIND(SWbemPrivilege, privilege_members, NULL, NULL, L"IsEnabled");

/* ---- the set ---- */

typedef struct {
	thing base;
	privilege *held[ARRAYSIZE(names)];
} privileges;

static HRESULT WINAPI privileges_get_NewEnum(privileges *self, IUnknown **out)
{
	IDispatch **const items = allocate(sizeof self->held);
	int index, count = 0;
	if (!items)
		return E_OUTOFMEMORY;
	for (index = 1; index < (int)ARRAYSIZE(names); ++index)
		if (self->held[index]) {
			items[count++] = (IDispatch *)self->held[index];
			thing_AddRef(self->held[index]);
		}
	return list_objects(items, count, out);
}

static HRESULT WINAPI privileges_Item(privileges *self, LONG number, privilege **out)
{
	*out = number > 0 && number < (LONG)ARRAYSIZE(names) ? self->held[number] : NULL;
	if (!*out)
		return tell(WBEM_E_NOT_FOUND);
	thing_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI privileges_get_Count(privileges *self, LONG *out)
{
	int index;
	*out = 0;
	for (index = 1; index < (int)ARRAYSIZE(names); ++index)
		*out += self->held[index] != NULL;
	return S_OK;
}
