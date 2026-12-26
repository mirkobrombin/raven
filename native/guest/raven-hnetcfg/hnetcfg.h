/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hnetcfg component: the firewall as programs see it. Their rules are kept in the registry where Windows keeps them, so that a program finds what
 * it added; what goes in and out of the computer is the host's own business and stays so. */
#ifndef RAVEN_HNETCFG_H
#define RAVEN_HNETCFG_H

#ifndef UNICODE
#define UNICODE
#endif
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <netfw.h>
#include <shlwapi.h>
#include "../raven-dual/dual.h"
#include "members.h"

/* The tool chain's enumeration has only the two with ports. */
#define NET_FW_IP_PROTOCOL_ANY 256

/* ---- rule.c ---- */

enum { RULE_NAME, RULE_DESCRIPTION, RULE_APPLICATION, RULE_SERVICE, RULE_LOCAL_PORTS, RULE_REMOTE_PORTS, RULE_LOCAL_ADDRESSES, RULE_REMOTE_ADDRESSES, RULE_ICMP,
	RULE_INTERFACE_TYPES, RULE_GROUPING, RULE_PACKAGE, RULE_OWNER, RULE_USERS, RULE_REMOTE_USERS, RULE_REMOTE_MACHINES, RULE_TEXTS };

typedef struct {
	thing base;
	WCHAR *texts[RULE_TEXTS];
	LONG protocol, direction, action, profiles, edge, secure;
	BOOL enabled;
	VARIANT interfaces;
	/* The name the registry has it by, once it is there, and the key it is in; from then on what changes is written. */
	WCHAR key[48];
	const WCHAR *place;
} rule;

rule *rule_new(void);
#define POLICY_KEY L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy"
#define RULES_KEY POLICY_KEY L"\\FirewallRules"
#define SERVICE_RULES_KEY POLICY_KEY L"\\RestrictedServices\\Configurable\\System"

/* The rules under a key of the registry, for the caller to let go of. */
int rules_read(const WCHAR *place, rule ***out);
void rules_free(rule **all, int count);
HRESULT rule_store(rule *self);
HRESULT rule_remove(const rule *self);
HRESULT rules_create(const WCHAR *place, INetFwRules **out);
/* The text of a rule changed, and written if it is a stored one. */
HRESULT rule_set_text(rule *self, int which, const WCHAR *text);

/* ---- policy.c ---- */

HRESULT policy2_create(IDispatch **out);
/* What the registry has for a profile, one of NET_FW_PROFILE2_, by the name of the value; part is a key within the profile's own, or NULL. */
BOOL profile_flag(LONG profile, const WCHAR *part, const WCHAR *name, BOOL otherwise);
HRESULT set_profile_flag(LONG profile, const WCHAR *part, const WCHAR *name, BOOL value);
HRESULT restore_defaults(void);
/* The networks Raven tells of are the user's own. */
#define CURRENT_PROFILE NET_FW_PROFILE2_PRIVATE

/* ---- legacy.c: the interfaces of Windows XP ---- */

HRESULT manager_create(IDispatch **out);
HRESULT application_create(IDispatch **out);
HRESULT port_create(IDispatch **out);

/* ---- product.c ---- */

HRESULT product_create(IDispatch **out);
HRESULT products_create(IDispatch **out);

#endif
