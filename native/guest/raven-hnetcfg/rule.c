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
