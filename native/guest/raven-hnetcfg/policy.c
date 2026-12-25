/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hnetcfg component: what holds for each kind of network, INetFwPolicy2, and the restrictions of services. */
#include "hnetcfg.h"

/* ---- the profiles in the registry ---- */

static HKEY profile_key(LONG profile, const WCHAR *part, BOOL make)
{
	const WCHAR *const name = profile & NET_FW_PROFILE2_DOMAIN ? L"DomainProfile" : profile & NET_FW_PROFILE2_PRIVATE ? L"StandardProfile" : L"PublicProfile";
	WCHAR path[260];
	HKEY key;
	wsprintfW(path, part ? L"%s\\%s\\%s" : L"%s\\%s", POLICY_KEY, name, part);
	if (make)
		return RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) ? NULL : key;
	return RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &key) ? NULL : key;
}

BOOL profile_flag(LONG profile, const WCHAR *part, const WCHAR *name, BOOL otherwise)
{
	const HKEY key = profile_key(profile, part, FALSE);
	DWORD value = 0, size = sizeof value, type;
	BOOL found;
	if (!key)
		return otherwise;
	found = !RegQueryValueExW(key, name, NULL, &type, (BYTE *)&value, &size) && type == REG_DWORD;
	RegCloseKey(key);
	return found ? value != 0 : otherwise;
}

/* More than one profile may be meant at once. */
HRESULT set_profile_flag(LONG profile, const WCHAR *part, const WCHAR *name, BOOL value)
{
	const DWORD stored = value != FALSE;
	LONG each, status = ERROR_SUCCESS;
	for (each = NET_FW_PROFILE2_DOMAIN; !status && each <= NET_FW_PROFILE2_PUBLIC; each <<= 1) {
		HKEY key;
		if (!(profile & each))
			continue;
		if (!(key = profile_key(each, part, TRUE)))
			return E_ACCESSDENIED;
		status = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&stored, sizeof stored);
		RegCloseKey(key);
	}
	return HRESULT_FROM_WIN32(status);
}

HRESULT restore_defaults(void)
{
	const LONG status = SHDeleteKeyW(HKEY_LOCAL_MACHINE, POLICY_KEY);
	return status == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(status);
}

/* ---- INetFwServiceRestriction ---- */

#define SERVICES_KEY POLICY_KEY L"\\RestrictedServices\\Configurable\\Services"

/* The service's name, with the program it is for where one is named. */
static HRESULT service_value(const WCHAR *service, const WCHAR *program, WCHAR *out, int size)
{
	const int name = service ? lstrlenW(service) : 0, rest = program ? lstrlenW(program) : 0;
	if (!name || name + rest + 2 > size)
		return E_INVALIDARG;
	lstrcpyW(out, service);
	if (rest) {
		lstrcatW(out, L"|");
		lstrcatW(out, program);
	}
	return S_OK;
}

static HRESULT WINAPI restriction_RestrictService(INetFwServiceRestriction *face, BSTR service, BSTR program, VARIANT_BOOL restrict_it, VARIANT_BOOL by_sid)
{
	const DWORD value = by_sid ? 2 : 1;
	WCHAR name[600];
	HKEY key;
	LONG status;
	if (FAILED(service_value(service, program, name, ARRAYSIZE(name))))
		return E_INVALIDARG;
	if ((status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, SERVICES_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL)))
		return HRESULT_FROM_WIN32(status);
	if (restrict_it)
		status = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof value);
	else if ((status = RegDeleteValueW(key, name)) == ERROR_FILE_NOT_FOUND)
		status = ERROR_SUCCESS;
	RegCloseKey(key);
	return HRESULT_FROM_WIN32(status);
}
