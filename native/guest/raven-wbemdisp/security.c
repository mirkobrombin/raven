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

static HRESULT WINAPI privileges_Add(privileges *self, LONG number, VARIANT_BOOL on, privilege **out)
{
	if (number <= 0 || number >= (LONG)ARRAYSIZE(names))
		return tell(WBEM_E_INVALID_PARAMETER);
	if (!self->held[number]) {
		if (!(self->held[number] = thing_new(sizeof(privilege), privilege_methods, &privilege_kind)))
			return E_OUTOFMEMORY;
		self->held[number]->number = number;
	}
	turn(self->held[number], on != VARIANT_FALSE);
	*out = self->held[number];
	thing_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI privileges_Remove(privileges *self, LONG number)
{
	if (number <= 0 || number >= (LONG)ARRAYSIZE(names) || !self->held[number])
		return tell(WBEM_E_NOT_FOUND);
	thing_Release(self->held[number]);
	self->held[number] = NULL;
	return S_OK;
}

static HRESULT WINAPI privileges_DeleteAll(privileges *self)
{
	int index;
	for (index = 1; index < (int)ARRAYSIZE(names); ++index)
		if (self->held[index]) {
			thing_Release(self->held[index]);
			self->held[index] = NULL;
		}
	return S_OK;
}

static HRESULT WINAPI privileges_AddAsString(privileges *self, BSTR name, VARIANT_BOOL on, privilege **out)
{
	int index;
	for (index = 1; name && index < (int)ARRAYSIZE(names); ++index)
		if (!lstrcmpiW(names[index], name))
			return privileges_Add(self, index, on, out);
	return tell(WBEM_E_INVALID_PARAMETER);
}

static const void *const privileges_methods[] = {BASE, privileges_get_NewEnum, privileges_Item, privileges_get_Count, privileges_Add, privileges_Remove,
	privileges_DeleteAll, privileges_AddAsString};
static const member privileges_members[] = {{L"_NewEnum", 7, GET, "", 'u'}, {L"Item", 8, METHOD, "l", 'u', 0, DISPID_VALUE}, {L"Count", 9, GET, "", 'l', 0, 1},
	{L"Add", 10, METHOD, "lo", 'u', 1, 2}, {L"Remove", 11, METHOD, "l", 0, 0, 3}, {L"DeleteAll", 12, METHOD, "", 0, 0, 4}, {L"AddAsString", 13, METHOD, "so", 'u', 1, 5}};

static void privileges_end(thing *face) { privileges_DeleteAll((privileges *)face); }

static const thing_kind privileges_kind = KIND(SWbemPrivilegeSet, privileges_members, privileges_end, NULL, NULL);

/* ---- the security ---- */

typedef struct {
	thing base;
	LONG impersonation, authentication;
	privileges *held;
} security;

static HRESULT WINAPI security_get_ImpersonationLevel(security *self, LONG *out) { return *out = self->impersonation, S_OK; }

static HRESULT WINAPI security_put_ImpersonationLevel(security *self, LONG level)
{
	if (level < wbemImpersonationLevelAnonymous || level > wbemImpersonationLevelDelegate)
		return tell(WBEM_E_INVALID_PARAMETER);
	return self->impersonation = level, S_OK;
}

static HRESULT WINAPI security_get_AuthenticationLevel(security *self, LONG *out) { return *out = self->authentication, S_OK; }

static HRESULT WINAPI security_put_AuthenticationLevel(security *self, LONG level)
{
	if (level < wbemAuthenticationLevelDefault || level > wbemAuthenticationLevelPktPrivacy)
		return tell(WBEM_E_INVALID_PARAMETER);
	return self->authentication = level, S_OK;
}

static HRESULT WINAPI security_get_Privileges(security *self, privileges **out)
{
	*out = NULL;
	if (!self->held && !(self->held = thing_new(sizeof(privileges), privileges_methods, &privileges_kind)))
		return E_OUTOFMEMORY;
	*out = self->held;
	thing_AddRef(*out);
	return S_OK;
}

static const void *const security_methods[] = {BASE, security_get_ImpersonationLevel, security_put_ImpersonationLevel, security_get_AuthenticationLevel,
	security_put_AuthenticationLevel, security_get_Privileges};
static const member security_members[] = {{L"ImpersonationLevel", 7, GET, "", 'l', 0, 1}, {L"ImpersonationLevel", 8, PUT, "l", 0, 0, 1},
	{L"AuthenticationLevel", 9, GET, "", 'l', 0, 2}, {L"AuthenticationLevel", 10, PUT, "l", 0, 0, 2}, {L"Privileges", 11, GET, "", 'u', 0, 3}};

static void security_end(thing *face)
{
	security *const self = (security *)face;
	if (self->held)
		thing_Release(self->held);
}

static const thing_kind security_kind = KIND(SWbemSecurity, security_members, security_end, NULL, NULL);

HRESULT security_of(IDispatch **kept, void *out)
{
	*(void **)out = NULL;
	if (!*kept) {
		security *const made = thing_new(sizeof *made, security_methods, &security_kind);
		if (!made)
			return E_OUTOFMEMORY;
		made->impersonation = wbemImpersonationLevelImpersonate;
		made->authentication = wbemAuthenticationLevelPktPrivacy;
		*kept = (IDispatch *)made;
	}
	*(IDispatch **)out = *kept;
	IDispatch_AddRef(*kept);
	return S_OK;
}
