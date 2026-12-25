/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hnetcfg component: one rule, its place in the registry and the list of all of them. */
#include "hnetcfg.h"

static void rule_end(thing *base)
{
	rule *const self = (rule *)base;
	int index;
	for (index = 0; index < RULE_TEXTS; ++index)
		SysFreeString(self->texts[index]);
	VariantClear(&self->interfaces);
}

/* ---- as text ---- */

typedef struct {
	WCHAR *text;
	SIZE_T size, room;
} writer;

static void put(writer *out, const WCHAR *text)
{
	const SIZE_T size = lstrlenW(text);
	if (out->size + size + 1 > out->room) {
		const SIZE_T room = (out->size + size + 1) * 2;
		WCHAR *const made = allocate(room * sizeof *made);
		if (!made)
			return;
		if (out->text)
			lstrcpyW(made, out->text);
		release_memory(out->text);
		out->text = made;
		out->room = room;
	}
	lstrcpyW(out->text + out->size, text);
	out->size += size;
}

static void put_field(writer *out, const WCHAR *name, const WCHAR *value)
{
	if (!value || !*value)
		return;
	put(out, name);
	put(out, L"=");
	put(out, value);
	put(out, L"|");
}

static void put_number(writer *out, const WCHAR *name, LONG value)
{
	WCHAR text[16];
	wsprintfW(text, L"%d", value);
	put_field(out, name, text);
}

/* Each part of a list between commas is a field of its own. */
static void put_list(writer *out, const WCHAR *name, const WCHAR *ranges, const WCHAR *list)
{
	while (list && *list) {
		const int size = StrCSpnW(list, L",");
		WCHAR *const part = StrDupW(list);
		if (part) {
			part[size] = 0;
			StrTrimW(part, L" ");
			if (lstrcmpW(part, L"*"))
				put_field(out, StrChrW(part, '-') && !StrChrW(part, ':') ? ranges : name, part);
			LocalFree(part);
		}
		list += size + (list[size] == ',');
	}
}

static WCHAR *rule_text(const rule *self)
{
	writer out = {0};
	put(&out, L"v2.30|");
	put_field(&out, L"Action", self->action == NET_FW_ACTION_ALLOW ? L"Allow" : L"Block");
	put_field(&out, L"Active", self->enabled ? L"TRUE" : L"FALSE");
	put_field(&out, L"Dir", self->direction == NET_FW_RULE_DIR_OUT ? L"Out" : L"In");
	if (self->protocol != NET_FW_IP_PROTOCOL_ANY)
		put_number(&out, L"Protocol", self->protocol);
	if ((self->profiles & 7) != 7) {
		put_field(&out, L"Profile", self->profiles & NET_FW_PROFILE2_DOMAIN ? L"Domain" : NULL);
		put_field(&out, L"Profile", self->profiles & NET_FW_PROFILE2_PRIVATE ? L"Private" : NULL);
		put_field(&out, L"Profile", self->profiles & NET_FW_PROFILE2_PUBLIC ? L"Public" : NULL);
	}
	put_list(&out, L"LPort", L"LPort2_10", self->texts[RULE_LOCAL_PORTS]);
	put_list(&out, L"RPort", L"RPort2_10", self->texts[RULE_REMOTE_PORTS]);
	put_list(&out, L"LA4", L"LA4", self->texts[RULE_LOCAL_ADDRESSES]);
	put_list(&out, L"RA4", L"RA4", self->texts[RULE_REMOTE_ADDRESSES]);
	put_list(&out, L"ICMP4", L"ICMP4", self->texts[RULE_ICMP]);
	if (self->texts[RULE_INTERFACE_TYPES] && lstrcmpiW(self->texts[RULE_INTERFACE_TYPES], L"All"))
		put_list(&out, L"IFType", L"IFType", self->texts[RULE_INTERFACE_TYPES]);
	put_field(&out, L"App", self->texts[RULE_APPLICATION]);
	put_field(&out, L"Svc", self->texts[RULE_SERVICE]);
	put_field(&out, L"Name", self->texts[RULE_NAME]);
	put_field(&out, L"Desc", self->texts[RULE_DESCRIPTION]);
	put_field(&out, L"EmbedCtxt", self->texts[RULE_GROUPING]);
	put_field(&out, L"Edge", self->edge ? L"TRUE" : NULL);
	put_field(&out, L"AppPkgId", self->texts[RULE_PACKAGE]);
	put_field(&out, L"LUOwn", self->texts[RULE_OWNER]);
	put_field(&out, L"LUAuth", self->texts[RULE_USERS]);
	put_field(&out, L"RUAuth", self->texts[RULE_REMOTE_USERS]);
	put_field(&out, L"RMauth", self->texts[RULE_REMOTE_MACHINES]);
	return out.text;
}

static void add_part(BSTR *text, const WCHAR *part)
{
	BSTR made;
	if (!*text) {
		*text = SysAllocString(part);
		return;
	}
	if ((made = SysAllocStringLen(NULL, SysStringLen(*text) + lstrlenW(part) + 1))) {
		lstrcpyW(made, *text);
		lstrcatW(made, L",");
		lstrcatW(made, part);
		SysFreeString(*text);
		*text = made;
	}
}

static void read_field(rule *self, const WCHAR *name, const WCHAR *value)
{
	static const struct {
		const WCHAR *name;
		int text;
	} known[] = {{L"LPort", RULE_LOCAL_PORTS}, {L"LPort2_10", RULE_LOCAL_PORTS}, {L"RPort", RULE_REMOTE_PORTS}, {L"RPort2_10", RULE_REMOTE_PORTS},
		{L"LA4", RULE_LOCAL_ADDRESSES}, {L"LA6", RULE_LOCAL_ADDRESSES}, {L"RA4", RULE_REMOTE_ADDRESSES}, {L"RA6", RULE_REMOTE_ADDRESSES}, {L"ICMP4", RULE_ICMP},
		{L"ICMP6", RULE_ICMP}, {L"IFType", RULE_INTERFACE_TYPES}, {L"App", RULE_APPLICATION}, {L"Svc", RULE_SERVICE}, {L"Name", RULE_NAME},
		{L"Desc", RULE_DESCRIPTION}, {L"EmbedCtxt", RULE_GROUPING}, {L"AppPkgId", RULE_PACKAGE}, {L"LUOwn", RULE_OWNER}, {L"LUAuth", RULE_USERS},
		{L"RUAuth", RULE_REMOTE_USERS}, {L"RMauth", RULE_REMOTE_MACHINES}};
	int index;
	if (!lstrcmpiW(name, L"Action"))
		self->action = lstrcmpiW(value, L"Allow") ? NET_FW_ACTION_BLOCK : NET_FW_ACTION_ALLOW;
	else if (!lstrcmpiW(name, L"Active"))
		self->enabled = !lstrcmpiW(value, L"TRUE");
	else if (!lstrcmpiW(name, L"Dir"))
		self->direction = lstrcmpiW(value, L"Out") ? NET_FW_RULE_DIR_IN : NET_FW_RULE_DIR_OUT;
	else if (!lstrcmpiW(name, L"Protocol"))
		self->protocol = StrToIntW(value);
	else if (!lstrcmpiW(name, L"Edge"))
		self->edge = !lstrcmpiW(value, L"TRUE");
	else if (!lstrcmpiW(name, L"Profile"))
		self->profiles = (self->profiles == NET_FW_PROFILE2_ALL ? 0 : self->profiles) | (!lstrcmpiW(value, L"Domain") ? NET_FW_PROFILE2_DOMAIN :
			!lstrcmpiW(value, L"Private") ? NET_FW_PROFILE2_PRIVATE : NET_FW_PROFILE2_PUBLIC);
	for (index = 0; index < (int)ARRAYSIZE(known); ++index)
		if (!lstrcmpiW(name, known[index].name))
			add_part(&self->texts[known[index].text], value);
}

/* "v2.30|Action=Allow|Active=TRUE|...". */
static void read_text(rule *self, WCHAR *text)
{
	self->enabled = FALSE;
	while (*text) {
		const int size = StrCSpnW(text, L"|");
		const BOOL last = !text[size];
		WCHAR *value;
		text[size] = 0;
		if ((value = StrChrW(text, '='))) {
			*value++ = 0;
			read_field(self, text, value);
		}
		if (last)
			break;
		text += size + 1;
	}
}

/* ---- in the registry ---- */

HRESULT rule_store(rule *self)
{
	WCHAR *const text = rule_text(self);
	HKEY key;
	LONG status;
	GUID made;
	if (!text)
		return E_OUTOFMEMORY;
	if (!self->place)
		self->place = RULES_KEY;
	if (!*self->key && (FAILED(CoCreateGuid(&made)) || !StringFromGUID2(&made, self->key, ARRAYSIZE(self->key)))) {
		release_memory(text);
		return E_FAIL;
	}
	status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, self->place, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL);
	if (!status) {
		status = RegSetValueExW(key, self->key, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof *text);
		RegCloseKey(key);
	}
	release_memory(text);
	return HRESULT_FROM_WIN32(status);
}

HRESULT rule_remove(const rule *self)
{
	HKEY key;
	LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, self->place, 0, KEY_SET_VALUE, &key);
	if (!status) {
		status = RegDeleteValueW(key, self->key);
		RegCloseKey(key);
	}
	return HRESULT_FROM_WIN32(status);
}

int rules_read(const WCHAR *place, rule ***out)
{
	HKEY key;
	DWORD index, values = 0, longest = 0;
	WCHAR *text;
	int count = 0;
	*out = NULL;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, place, 0, KEY_QUERY_VALUE, &key))
		return 0;
	RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL, &values, NULL, &longest, NULL, NULL);
	text = allocate(longest + 2 * sizeof *text);
	*out = allocate((values + 1) * sizeof **out);
	for (index = 0; text && *out && index < values; ++index) {
		WCHAR name[260];
		DWORD name_size = ARRAYSIZE(name), size = longest, type;
		rule *made;
		if (RegEnumValueW(key, index, name, &name_size, NULL, &type, (BYTE *)text, &size) || type != REG_SZ || !(made = rule_new()))
			continue;
		text[size / sizeof *text] = 0;
		read_text(made, text);
		lstrcpynW(made->key, name, ARRAYSIZE(made->key));
		made->place = place;
		(*out)[count++] = made;
	}
	release_memory(text);
	RegCloseKey(key);
	return count;
}

void rules_free(rule **all, int count)
{
	while (count--)
		if (all[count])
			thing_Release(all[count]);
	release_memory(all);
}

/* ---- the members of a rule ---- */

static HRESULT changed(rule *self) { return *self->key ? rule_store(self) : S_OK; }

HRESULT rule_set_text(rule *self, int which, const WCHAR *text)
{
	const BSTR made = text ? SysAllocString(text) : NULL;
	if (text && !made)
		return E_OUTOFMEMORY;
	/* The bar parts the fields of a stored rule. */
	if (text && StrChrW(text, '|')) {
		SysFreeString(made);
		return E_INVALIDARG;
	}
	SysFreeString(self->texts[which]);
	self->texts[which] = made;
	return changed(self);
}

#define TEXT_MEMBER(name, which) \
	static HRESULT WINAPI rule_get_##name(INetFwRule3 *face, BSTR *out) { return give_text(out, ((rule *)face)->texts[which]); } \
	static HRESULT WINAPI rule_put_##name(INetFwRule3 *face, BSTR text) { return rule_set_text((rule *)face, which, text); }

#define NUMBER_MEMBER(name, type, part, valid) \
	static HRESULT WINAPI rule_get_##name(INetFwRule3 *face, type *out) \
	{ \
		if (!out) \
			return E_POINTER; \
		*out = (type)((rule *)face)->part; \
		return S_OK; \
	} \
	static HRESULT WINAPI rule_put_##name(INetFwRule3 *face, type value) \
	{ \
		if (!(valid)) \
			return E_INVALIDARG; \
		((rule *)face)->part = value; \
		return changed((rule *)face); \
	}

TEXT_MEMBER(Description, RULE_DESCRIPTION)
TEXT_MEMBER(ApplicationName, RULE_APPLICATION)
TEXT_MEMBER(ServiceName, RULE_SERVICE)
TEXT_MEMBER(IcmpTypesAndCodes, RULE_ICMP)
TEXT_MEMBER(Grouping, RULE_GROUPING)
TEXT_MEMBER(LocalAppPackageId, RULE_PACKAGE)
TEXT_MEMBER(LocalUserOwner, RULE_OWNER)
TEXT_MEMBER(LocalUserAuthorizedList, RULE_USERS)
TEXT_MEMBER(RemoteUserAuthorizedList, RULE_REMOTE_USERS)
TEXT_MEMBER(RemoteMachineAuthorizedList, RULE_REMOTE_MACHINES)
NUMBER_MEMBER(Protocol, LONG, protocol, value >= 0 && value <= 256)
NUMBER_MEMBER(Direction, NET_FW_RULE_DIRECTION, direction, value == NET_FW_RULE_DIR_IN || value == NET_FW_RULE_DIR_OUT)
NUMBER_MEMBER(Profiles, LONG, profiles, value != 0)
NUMBER_MEMBER(Action, NET_FW_ACTION, action, value == NET_FW_ACTION_BLOCK || value == NET_FW_ACTION_ALLOW)
NUMBER_MEMBER(EdgeTraversalOptions, LONG, edge, value >= 0 && value <= 3)
NUMBER_MEMBER(SecureFlags, LONG, secure, value >= 0 && value <= 4)

static HRESULT WINAPI rule_get_Name(INetFwRule3 *face, BSTR *out) { return give_text(out, ((rule *)face)->texts[RULE_NAME]); }

static HRESULT WINAPI rule_put_Name(INetFwRule3 *face, BSTR text)
{
	return !text || !*text || !lstrcmpiW(text, L"all") ? E_INVALIDARG : rule_set_text((rule *)face, RULE_NAME, text);
}

/* Ports go with the protocols that have them. */
static BOOL has_ports(const rule *self) { return self->protocol == NET_FW_IP_PROTOCOL_TCP || self->protocol == NET_FW_IP_PROTOCOL_UDP; }

static HRESULT get_ports(const rule *self, int which, BSTR *out)
{
	const WCHAR *const own = self->texts[which];
	return give_text(out, own && *own ? own : has_ports(self) ? L"*" : NULL);
}

static HRESULT put_ports(rule *self, int which, BSTR text)
{
	const WCHAR *at;
	if (text && *text && !has_ports(self))
		return E_INVALIDARG;
	for (at = text; at && *at; ++at)
		if (!(*at >= '0' && *at <= '9') && !StrChrW(L",- *", *at) && !IsCharAlphaW(*at))
			return E_INVALIDARG;
	return rule_set_text(self, which, text);
}

static HRESULT WINAPI rule_get_LocalPorts(INetFwRule3 *face, BSTR *out) { return get_ports((rule *)face, RULE_LOCAL_PORTS, out); }
static HRESULT WINAPI rule_put_LocalPorts(INetFwRule3 *face, BSTR text) { return put_ports((rule *)face, RULE_LOCAL_PORTS, text); }
static HRESULT WINAPI rule_get_RemotePorts(INetFwRule3 *face, BSTR *out) { return get_ports((rule *)face, RULE_REMOTE_PORTS, out); }
static HRESULT WINAPI rule_put_RemotePorts(INetFwRule3 *face, BSTR text) { return put_ports((rule *)face, RULE_REMOTE_PORTS, text); }

static HRESULT get_addresses(const rule *self, int which, BSTR *out)
{
	return give_text(out, self->texts[which] && *self->texts[which] ? self->texts[which] : L"*");
}

static HRESULT WINAPI rule_get_LocalAddresses(INetFwRule3 *face, BSTR *out) { return get_addresses((rule *)face, RULE_LOCAL_ADDRESSES, out); }
static HRESULT WINAPI rule_put_LocalAddresses(INetFwRule3 *face, BSTR text) { return rule_set_text((rule *)face, RULE_LOCAL_ADDRESSES, text); }
static HRESULT WINAPI rule_get_RemoteAddresses(INetFwRule3 *face, BSTR *out) { return get_addresses((rule *)face, RULE_REMOTE_ADDRESSES, out); }
static HRESULT WINAPI rule_put_RemoteAddresses(INetFwRule3 *face, BSTR text) { return rule_set_text((rule *)face, RULE_REMOTE_ADDRESSES, text); }

static HRESULT WINAPI rule_get_Interfaces(INetFwRule3 *face, VARIANT *out)
{
	VariantInit(out);
	return VariantCopy(out, &((rule *)face)->interfaces);
}

static HRESULT WINAPI rule_put_Interfaces(INetFwRule3 *face, VARIANT value) { return VariantCopy(&((rule *)face)->interfaces, &value); }

static HRESULT WINAPI rule_get_InterfaceTypes(INetFwRule3 *face, BSTR *out)
{
	const WCHAR *const own = ((rule *)face)->texts[RULE_INTERFACE_TYPES];
	return give_text(out, own && *own ? own : L"All");
}

static HRESULT WINAPI rule_put_InterfaceTypes(INetFwRule3 *face, BSTR text) { return rule_set_text((rule *)face, RULE_INTERFACE_TYPES, text); }

#define TRUTH_MEMBER(name, part) \
	static HRESULT WINAPI rule_get_##name(INetFwRule3 *face, VARIANT_BOOL *out) { return *out = ((rule *)face)->part ? VARIANT_TRUE : VARIANT_FALSE, S_OK; } \
	static HRESULT WINAPI rule_put_##name(INetFwRule3 *face, VARIANT_BOOL value) \
	{ \
		((rule *)face)->part = value != VARIANT_FALSE; \
		return changed((rule *)face); \
	}

TRUTH_MEMBER(Enabled, enabled)
TRUTH_MEMBER(EdgeTraversal, edge)

#define BOTH(name) rule_get_##name, rule_put_##name

static const INetFwRule3Vtbl rule_methods = {BASE, BOTH(Name), BOTH(Description), BOTH(ApplicationName), BOTH(ServiceName), BOTH(Protocol), BOTH(LocalPorts),
	BOTH(RemotePorts), BOTH(LocalAddresses), BOTH(RemoteAddresses), BOTH(IcmpTypesAndCodes), BOTH(Direction), BOTH(Interfaces), BOTH(InterfaceTypes), BOTH(Enabled),
	BOTH(Grouping), BOTH(Profiles), BOTH(EdgeTraversal), BOTH(Action), BOTH(EdgeTraversalOptions), BOTH(LocalAppPackageId), BOTH(LocalUserOwner),
	BOTH(LocalUserAuthorizedList), BOTH(RemoteUserAuthorizedList), BOTH(RemoteMachineAuthorizedList), BOTH(SecureFlags)};

static const thing_kind rule_kind = {{&IID_INetFwRule, &IID_INetFwRule2, &IID_INetFwRule3}, rule_members, ARRAYSIZE(rule_members), rule_end, .type = L"INetFwRule3"};

rule *rule_new(void)
{
	rule *const made = thing_new(sizeof *made, &rule_methods, &rule_kind);
	if (made) {
		made->protocol = NET_FW_IP_PROTOCOL_ANY;
		made->direction = NET_FW_RULE_DIR_IN;
		made->action = NET_FW_ACTION_ALLOW;
		made->profiles = NET_FW_PROFILE2_ALL;
	}
	return made;
}

/* ---- all of them ---- */

typedef struct {
	thing base;
	const WCHAR *place;
} rule_list;


static HRESULT WINAPI rules_get_Count(INetFwRules *face, LONG *out)
{
	rule **all;
	*out = rules_read(((rule_list *)face)->place, &all);
	rules_free(all, *out);
	return S_OK;
}

/* The rule as its members tell it, whoever made it. */
static HRESULT copy_rule(INetFwRule *from, rule *made)
{
	INetFwRule *const own = (INetFwRule *)made;
	BSTR text = NULL;
	LONG number;
	NET_FW_RULE_DIRECTION direction;
	NET_FW_ACTION action;
	VARIANT_BOOL truth;
	HRESULT status = INetFwRule_get_Name(from, &text);
	if (SUCCEEDED(status) && (!text || !*text))
		status = E_INVALIDARG;
	if (SUCCEEDED(status))
		status = INetFwRule_put_Name(own, text);
	SysFreeString(text);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(INetFwRule_get_Protocol(from, &number)))
		INetFwRule_put_Protocol(own, number);
#define COPY_TEXT(name) \
	text = NULL; \
	if (SUCCEEDED(INetFwRule_get_##name(from, &text)) && text && lstrcmpW(text, L"*")) \
		INetFwRule_put_##name(own, text); \
	SysFreeString(text);
	COPY_TEXT(Description)
	COPY_TEXT(ApplicationName)
	COPY_TEXT(ServiceName)
	COPY_TEXT(LocalPorts)
	COPY_TEXT(RemotePorts)
	COPY_TEXT(LocalAddresses)
	COPY_TEXT(RemoteAddresses)
	COPY_TEXT(IcmpTypesAndCodes)
	COPY_TEXT(InterfaceTypes)
	COPY_TEXT(Grouping)
	if (SUCCEEDED(INetFwRule_get_Direction(from, &direction)))
		INetFwRule_put_Direction(own, direction);
	if (SUCCEEDED(INetFwRule_get_Action(from, &action)))
		INetFwRule_put_Action(own, action);
	if (SUCCEEDED(INetFwRule_get_Profiles(from, &number)))
		INetFwRule_put_Profiles(own, number);
	if (SUCCEEDED(INetFwRule_get_Enabled(from, &truth)))
		INetFwRule_put_Enabled(own, truth);
	if (SUCCEEDED(INetFwRule_get_EdgeTraversal(from, &truth)))
		INetFwRule_put_EdgeTraversal(own, truth);
	return S_OK;
}

static HRESULT WINAPI rules_Add(INetFwRules *face, INetFwRule *given)
{
	INetFwRule *asked;
	rule *made;
	HRESULT status;
	/* A script may hand over any object at all. */
	if (!given || FAILED(IUnknown_QueryInterface((IUnknown *)given, &IID_INetFwRule, (void **)&asked)))
		return E_INVALIDARG;
	if (asked->lpVtbl == (const void *)&rule_methods) {
		/* A new rule is the one in the list from here on; one that is there already is written again. */
		made = (rule *)asked;
		if (!made->place)
			made->place = ((rule_list *)face)->place;
		status = made->texts[RULE_NAME] ? rule_store(made) : E_INVALIDARG;
		INetFwRule_Release(asked);
		return status;
	}
	if (!(made = rule_new())) {
		INetFwRule_Release(asked);
		return E_OUTOFMEMORY;
	}
	status = copy_rule(asked, made);
	made->place = ((rule_list *)face)->place;
	if (SUCCEEDED(status))
		status = rule_store(made);
	INetFwRule_Release(asked);
	thing_Release(made);
	return status;
}

static HRESULT WINAPI rules_Remove(INetFwRules *face, BSTR name)
{
	rule **all;
	const int count = rules_read(((rule_list *)face)->place, &all);
	int index;
	HRESULT status = S_OK;
	for (index = 0; name && index < count; ++index)
		if (all[index]->texts[RULE_NAME] && !lstrcmpiW(all[index]->texts[RULE_NAME], name)) {
			status = rule_remove(all[index]);
			break;
		}
	rules_free(all, count);
	return name ? status : E_INVALIDARG;
}

static HRESULT WINAPI rules_Item(INetFwRules *face, BSTR name, INetFwRule **out)
{
	rule **all;
	const int count = rules_read(((rule_list *)face)->place, &all);
	int index;
	*out = NULL;
	for (index = 0; name && !*out && index < count; ++index)
		if (all[index]->texts[RULE_NAME] && !lstrcmpiW(all[index]->texts[RULE_NAME], name)) {
			*out = (INetFwRule *)all[index];
			all[index] = NULL;
		}
	rules_free(all, count);
	return *out ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static HRESULT WINAPI rules_get__NewEnum(INetFwRules *face, IUnknown **out)
{
	rule **all;
	const int count = rules_read(((rule_list *)face)->place, &all);
	return list_objects((IDispatch **)all, count, out);
}

static const INetFwRulesVtbl rules_methods = {BASE, rules_get_Count, rules_Add, rules_Remove, rules_Item, rules_get__NewEnum};
static const thing_kind rules_kind = {{&IID_INetFwRules}, rules_members, ARRAYSIZE(rules_members), NULL, .type = L"INetFwRules"};

HRESULT rules_create(const WCHAR *place, INetFwRules **out)
{
	rule_list *const made = thing_new(sizeof *made, &rules_methods, &rules_kind);
	if (made)
		made->place = place;
	*out = (INetFwRules *)made;
	return made ? S_OK : E_OUTOFMEMORY;
}
