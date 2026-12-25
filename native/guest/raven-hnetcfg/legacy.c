/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hnetcfg component: the firewall as Windows XP had it, with programs, ports and services let through. What a program adds here are rules like any
 * other: one for TCP and one for UDP for a program, one for a port. */
#include "hnetcfg.h"

/* ---- what is let through ---- */

enum { A_PROGRAM, A_PORT, A_SERVICE, REMOTE_ADMINISTRATION };

typedef struct {
	thing base;
	int kind;
	BSTR name, image, addresses;
	LONG version, protocol, port, type;
	BOOL enabled, stored;
} exception;

static void exception_end(thing *base)
{
	exception *const self = (exception *)base;
	SysFreeString(self->name);
	SysFreeString(self->image);
	SysFreeString(self->addresses);
}

/* The rule stands for this program or this port. */
static BOOL stands_for(const rule *each, int kind, const WCHAR *image, LONG port, LONG protocol)
{
	const WCHAR *const program = each->texts[RULE_APPLICATION], *const ports = each->texts[RULE_LOCAL_PORTS];
	if (each->direction != NET_FW_RULE_DIR_IN || each->action != NET_FW_ACTION_ALLOW || (each->texts[RULE_SERVICE] && *each->texts[RULE_SERVICE]))
		return FALSE;
	if (kind == A_PROGRAM)
		return program && *program && (!ports || !*ports) && (!image || !lstrcmpiW(program, image));
	return (!program || !*program) && ports && *ports >= '0' && *ports <= '9' && !StrPBrkW(ports, L",-") && (!port || (StrToIntW(ports) == port && each->protocol == protocol));
}

/* "LocalSubnet" and nothing are the scopes that have a name. */
static NET_FW_SCOPE scope_of(const WCHAR *addresses)
{
	return !addresses || !*addresses || !lstrcmpW(addresses, L"*") ? NET_FW_SCOPE_ALL : !lstrcmpiW(addresses, L"LocalSubnet") ? NET_FW_SCOPE_LOCAL_SUBNET : NET_FW_SCOPE_CUSTOM;
}

/* The settings of services and of remote administration, which are no rules, by the name of their key within the profile. */
static const WCHAR *part_of(const exception *self)
{
	static const WCHAR *const parts[] = {L"Services\\FileAndPrint", L"Services\\UPnPFramework", L"Services\\RemoteDesktop"};
	return self->kind == REMOTE_ADMINISTRATION ? L"RemoteAdminSettings" : parts[self->type];
}

static HRESULT write_rule(const exception *self, rule *into)
{
	HRESULT status = rule_set_text(into, RULE_NAME, self->name && *self->name ? self->name : self->kind == A_PROGRAM ? PathFindFileNameW(self->image) : L"Port");
	into->direction = NET_FW_RULE_DIR_IN;
	into->action = NET_FW_ACTION_ALLOW;
	into->enabled = self->enabled;
	if (SUCCEEDED(status))
		status = rule_set_text(into, RULE_REMOTE_ADDRESSES, scope_of(self->addresses) == NET_FW_SCOPE_ALL ? NULL : self->addresses);
	if (SUCCEEDED(status) && self->kind == A_PROGRAM)
		status = rule_set_text(into, RULE_APPLICATION, self->image);
	if (SUCCEEDED(status) && self->kind == A_PORT) {
		WCHAR number[16];
		wsprintfW(number, L"%d", self->port);
		into->protocol = self->protocol;
		status = rule_set_text(into, RULE_LOCAL_PORTS, number);
	}
	return SUCCEEDED(status) ? rule_store(into) : status;
}

/* The rules that stand for it are written again, or made where there are none. */
static HRESULT store(exception *self)
{
	static const LONG protocols[] = {NET_FW_IP_PROTOCOL_TCP, NET_FW_IP_PROTOCOL_UDP};
	rule **all;
	int count, index, found = 0;
	HRESULT status = S_OK;
	if (self->kind == A_SERVICE || self->kind == REMOTE_ADMINISTRATION)
		return set_profile_flag(CURRENT_PROFILE, part_of(self), L"Enabled", self->enabled);
	count = rules_read(RULES_KEY, &all);
	for (index = 0; SUCCEEDED(status) && index < count; ++index)
		if (stands_for(all[index], self->kind, self->image, self->port, self->protocol)) {
			status = write_rule(self, all[index]);
			++found;
		}
	rules_free(all, count);
	for (index = 0; SUCCEEDED(status) && !found && index < (self->kind == A_PROGRAM ? 2 : 1); ++index) {
		rule *const made = rule_new();
		if (!made)
			return E_OUTOFMEMORY;
		made->protocol = protocols[index];
		status = write_rule(self, made);
		thing_Release(made);
	}
	if (SUCCEEDED(status))
		self->stored = TRUE;
	return status;
}

static HRESULT changed(exception *self) { return self->stored ? store(self) : S_OK; }

static HRESULT put_text(exception *self, BSTR *part, BSTR text)
{
	BSTR made;
	if (!text || !*text || StrChrW(text, '|'))
		return E_INVALIDARG;
	if (!(made = SysAllocString(text)))
		return E_OUTOFMEMORY;
	SysFreeString(*part);
	*part = made;
	return changed(self);
}

#define SELF ((exception *)face)

static HRESULT WINAPI exception_get_Name(void *face, BSTR *out) { return give_text(out, SELF->name); }
static HRESULT WINAPI exception_put_Name(void *face, BSTR text) { return put_text(SELF, &SELF->name, text); }
static HRESULT WINAPI exception_get_Image(void *face, BSTR *out) { return give_text(out, SELF->image); }

/* Programs give the path with variables of the environment, or in its short form; it is kept whole. */
static HRESULT WINAPI exception_put_Image(void *face, BSTR text)
{
	WCHAR expanded[MAX_PATH], whole[MAX_PATH];
	BSTR made;
	HRESULT status;
	if (!text || !*text)
		return E_INVALIDARG;
	if (!ExpandEnvironmentStringsW(text, expanded, MAX_PATH) || !GetFullPathNameW(expanded, MAX_PATH, whole, NULL))
		return HRESULT_FROM_WIN32(GetLastError());
	if (!GetLongPathNameW(whole, expanded, MAX_PATH))
		lstrcpyW(expanded, whole);
	made = SysAllocString(expanded);
	status = made ? put_text(SELF, &SELF->image, made) : E_OUTOFMEMORY;
	SysFreeString(made);
	return status;
}

static HRESULT WINAPI exception_get_IpVersion(void *face, NET_FW_IP_VERSION *out) { return *out = SELF->version, S_OK; }

static HRESULT WINAPI exception_put_IpVersion(void *face, NET_FW_IP_VERSION version)
{
	if (version < NET_FW_IP_VERSION_V4 || version >= NET_FW_IP_VERSION_MAX)
		return E_INVALIDARG;
	SELF->version = version;
	return S_OK;
}

static HRESULT WINAPI exception_get_Protocol(void *face, NET_FW_IP_PROTOCOL *out) { return *out = SELF->protocol, S_OK; }

static HRESULT WINAPI exception_put_Protocol(void *face, NET_FW_IP_PROTOCOL protocol)
{
	if ((protocol != NET_FW_IP_PROTOCOL_TCP && protocol != NET_FW_IP_PROTOCOL_UDP) || SELF->stored)
		return E_INVALIDARG;
	SELF->protocol = protocol;
	return S_OK;
}

static HRESULT WINAPI exception_get_Port(void *face, LONG *out) { return *out = SELF->port, S_OK; }

static HRESULT WINAPI exception_put_Port(void *face, LONG port)
{
	if (port < 1 || port > 65535 || SELF->stored)
		return E_INVALIDARG;
	SELF->port = port;
	return S_OK;
}
