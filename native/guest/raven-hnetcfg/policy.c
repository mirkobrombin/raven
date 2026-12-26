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

static HRESULT WINAPI restriction_ServiceRestricted(INetFwServiceRestriction *face, BSTR service, BSTR program, VARIANT_BOOL *out)
{
	WCHAR name[600];
	HKEY key;
	if (!out)
		return E_POINTER;
	*out = VARIANT_FALSE;
	if (FAILED(service_value(service, program, name, ARRAYSIZE(name))))
		return E_INVALIDARG;
	if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, SERVICES_KEY, 0, KEY_QUERY_VALUE, &key)) {
		if (!RegQueryValueExW(key, name, NULL, NULL, NULL, NULL))
			*out = VARIANT_TRUE;
		RegCloseKey(key);
	}
	return S_OK;
}

static HRESULT WINAPI restriction_get_Rules(INetFwServiceRestriction *face, INetFwRules **out) { return rules_create(SERVICE_RULES_KEY, out); }

static const INetFwServiceRestrictionVtbl restriction_methods = {BASE, restriction_RestrictService, restriction_ServiceRestricted, restriction_get_Rules};
static const thing_kind restriction_kind = {{&IID_INetFwServiceRestriction}, servicerestriction_members, ARRAYSIZE(servicerestriction_members), NULL, .type = L"INetFwServiceRestriction"};

/* ---- INetFwPolicy2 ---- */

static BOOL one_profile(LONG profile) { return profile == NET_FW_PROFILE2_DOMAIN || profile == NET_FW_PROFILE2_PRIVATE || profile == NET_FW_PROFILE2_PUBLIC; }

static HRESULT WINAPI policy_get_CurrentProfileTypes(INetFwPolicy2 *face, LONG *out) { return out ? *out = CURRENT_PROFILE, S_OK : E_POINTER; }

#define FLAG_MEMBER(member, value, otherwise) \
	static HRESULT WINAPI policy_get_##member(INetFwPolicy2 *face, NET_FW_PROFILE_TYPE2 profile, VARIANT_BOOL *out) \
	{ \
		if (!out || !one_profile(profile)) \
			return out ? E_INVALIDARG : E_POINTER; \
		*out = profile_flag(profile, NULL, value, otherwise) ? VARIANT_TRUE : VARIANT_FALSE; \
		return S_OK; \
	} \
	static HRESULT WINAPI policy_put_##member(INetFwPolicy2 *face, NET_FW_PROFILE_TYPE2 profile, VARIANT_BOOL set) \
	{ \
		return profile & 7 ? set_profile_flag(profile, NULL, value, set != VARIANT_FALSE) : E_INVALIDARG; \
	}

FLAG_MEMBER(FirewallEnabled, L"EnableFirewall", TRUE)
FLAG_MEMBER(BlockAllInboundTraffic, L"DoNotAllowExceptions", FALSE)
FLAG_MEMBER(NotificationsDisabled, L"DisableNotifications", FALSE)
FLAG_MEMBER(UnicastResponsesToMulticastBroadcastDisabled, L"DisableUnicastResponsesToMulticastBroadcast", FALSE)

/* The registry has 1 for what is blocked. */
#define ACTION_MEMBER(member, blocked) \
	static HRESULT WINAPI policy_get_##member(INetFwPolicy2 *face, NET_FW_PROFILE_TYPE2 profile, NET_FW_ACTION *out) \
	{ \
		if (!out || !one_profile(profile)) \
			return out ? E_INVALIDARG : E_POINTER; \
		*out = profile_flag(profile, NULL, L"" #member, blocked) ? NET_FW_ACTION_BLOCK : NET_FW_ACTION_ALLOW; \
		return S_OK; \
	} \
	static HRESULT WINAPI policy_put_##member(INetFwPolicy2 *face, NET_FW_PROFILE_TYPE2 profile, NET_FW_ACTION action) \
	{ \
		if (!(profile & 7) || (action != NET_FW_ACTION_BLOCK && action != NET_FW_ACTION_ALLOW)) \
			return E_INVALIDARG; \
		return set_profile_flag(profile, NULL, L"" #member, action == NET_FW_ACTION_BLOCK); \
	}

ACTION_MEMBER(DefaultInboundAction, TRUE)
ACTION_MEMBER(DefaultOutboundAction, FALSE)

/* The connections the firewall leaves alone, by their names, as an array of texts; the registry has them in one value of several strings. */
static HRESULT WINAPI policy_get_ExcludedInterfaces(INetFwPolicy2 *face, NET_FW_PROFILE_TYPE2 profile, VARIANT *out)
{
	WCHAR *text = NULL;
	const WCHAR *at;
	DWORD size = 0, type;
	LONG count = 0;
	HKEY key;
	if (!out || !one_profile(profile))
		return out ? E_INVALIDARG : E_POINTER;
	VariantInit(out);
	if (!(key = profile_key(profile, NULL, FALSE)))
		return S_OK;
	if (!RegQueryValueExW(key, L"DisabledInterfaces", NULL, &type, NULL, &size) && type == REG_MULTI_SZ && (text = allocate(size + 2 * sizeof *text)))
		RegQueryValueExW(key, L"DisabledInterfaces", NULL, &type, (BYTE *)text, &size);
	RegCloseKey(key);
	for (at = text; at && *at; at += lstrlenW(at) + 1)
		++count;
	if (count && (out->parray = SafeArrayCreateVector(VT_VARIANT, 0, count))) {
		LONG index = 0;
		out->vt = VT_ARRAY | VT_VARIANT;
		for (at = text; *at; at += lstrlenW(at) + 1, ++index) {
			VARIANT one;
			one.vt = VT_BSTR;
			one.bstrVal = SysAllocString(at);
			SafeArrayPutElement(out->parray, &index, &one);
			VariantClear(&one);
		}
	}
	release_memory(text);
	return S_OK;
}

static HRESULT WINAPI policy_put_ExcludedInterfaces(INetFwPolicy2 *face, NET_FW_PROFILE_TYPE2 profile, VARIANT value)
{
	WCHAR text[1024];
	LONG low = 0, high = -1, index;
	DWORD size = 0;
	HKEY key;
	LONG status;
	if (!one_profile(profile))
		return E_INVALIDARG;
	if (value.vt == (VT_ARRAY | VT_VARIANT)) {
		SafeArrayGetLBound(value.parray, 1, &low);
		SafeArrayGetUBound(value.parray, 1, &high);
	} else if (value.vt != VT_EMPTY) {
		return E_INVALIDARG;
	}
	for (index = low; index <= high; ++index) {
		VARIANT one;
		VariantInit(&one);
		if (FAILED(SafeArrayGetElement(value.parray, &index, &one)) || one.vt != VT_BSTR || !one.bstrVal || size + SysStringLen(one.bstrVal) + 2 > ARRAYSIZE(text)) {
			VariantClear(&one);
			return E_INVALIDARG;
		}
		lstrcpyW(text + size, one.bstrVal);
		size += lstrlenW(text + size) + 1;
		VariantClear(&one);
	}
	text[size++] = 0;
	if (!(key = profile_key(profile, NULL, TRUE)))
		return E_ACCESSDENIED;
	status = RegSetValueExW(key, L"DisabledInterfaces", 0, REG_MULTI_SZ, (const BYTE *)text, size * sizeof *text);
	RegCloseKey(key);
	return HRESULT_FROM_WIN32(status);
}

static HRESULT WINAPI policy_get_Rules(INetFwPolicy2 *face, INetFwRules **out) { return rules_create(RULES_KEY, out); }

static HRESULT WINAPI policy_get_ServiceRestriction(INetFwPolicy2 *face, INetFwServiceRestriction **out)
{
	*out = thing_new(sizeof(thing), &restriction_methods, &restriction_kind);
	return *out ? S_OK : E_OUTOFMEMORY;
}

/* The rules of a group, which go on and off together. */
static HRESULT WINAPI policy_EnableRuleGroup(INetFwPolicy2 *face, LONG profiles, BSTR group, VARIANT_BOOL enable)
{
	rule **all;
	const int count = rules_read(RULES_KEY, &all);
	HRESULT status = group && *group ? HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) : E_INVALIDARG;
	int index;
	for (index = 0; group && *group && index < count; ++index)
		if (all[index]->profiles & profiles && all[index]->texts[RULE_GROUPING] && !lstrcmpiW(all[index]->texts[RULE_GROUPING], group)) {
			all[index]->enabled = enable != VARIANT_FALSE;
			if (FAILED(status = rule_store(all[index])))
				break;
		}
	rules_free(all, count);
	return status;
}

static HRESULT WINAPI policy_IsRuleGroupEnabled(INetFwPolicy2 *face, LONG profiles, BSTR group, VARIANT_BOOL *out)
{
	rule **all;
	int index, count, found = 0, enabled = 0;
	if (!out || !group || !*group)
		return out ? E_INVALIDARG : E_POINTER;
	count = rules_read(RULES_KEY, &all);
	for (index = 0; index < count; ++index)
		if (all[index]->profiles & profiles && all[index]->texts[RULE_GROUPING] && !lstrcmpiW(all[index]->texts[RULE_GROUPING], group)) {
			++found;
			enabled += all[index]->enabled;
		}
	rules_free(all, count);
	*out = found && found == enabled ? VARIANT_TRUE : VARIANT_FALSE;
	return found ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static HRESULT WINAPI policy_RestoreLocalFirewallDefaults(INetFwPolicy2 *face) { return restore_defaults(); }

static HRESULT WINAPI policy_get_IsRuleGroupCurrentlyEnabled(INetFwPolicy2 *face, BSTR group, VARIANT_BOOL *out)
{
	return policy_IsRuleGroupEnabled(face, CURRENT_PROFILE, group, out);
}

static HRESULT WINAPI policy_get_LocalPolicyModifyState(INetFwPolicy2 *face, NET_FW_MODIFY_STATE *out)
{
	return out ? *out = NET_FW_MODIFY_STATE_OK, S_OK : E_POINTER;
}

#define BOTH(name) policy_get_##name, policy_put_##name

static const INetFwPolicy2Vtbl policy_methods = {BASE, policy_get_CurrentProfileTypes, BOTH(FirewallEnabled), BOTH(ExcludedInterfaces), BOTH(BlockAllInboundTraffic),
	BOTH(NotificationsDisabled), BOTH(UnicastResponsesToMulticastBroadcastDisabled), policy_get_Rules, policy_get_ServiceRestriction, policy_EnableRuleGroup,
	policy_IsRuleGroupEnabled, policy_RestoreLocalFirewallDefaults, BOTH(DefaultInboundAction), BOTH(DefaultOutboundAction), policy_get_IsRuleGroupCurrentlyEnabled,
	policy_get_LocalPolicyModifyState};
static const thing_kind policy_kind = {{&IID_INetFwPolicy2}, policy2_members, ARRAYSIZE(policy2_members), NULL, .type = L"INetFwPolicy2"};

HRESULT policy2_create(IDispatch **out)
{
	*out = thing_new(sizeof(thing), &policy_methods, &policy_kind);
	return *out ? S_OK : E_OUTOFMEMORY;
}
