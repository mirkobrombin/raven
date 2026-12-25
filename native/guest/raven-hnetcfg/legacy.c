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
