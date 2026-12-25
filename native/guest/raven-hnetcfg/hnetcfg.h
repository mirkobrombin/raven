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
#include "members.h"

/* The tool chain's enumeration has only the two with ports. */
#define NET_FW_IP_PROTOCOL_ANY 256

extern LONG objects;

void *allocate(SIZE_T size);
void release_memory(void *memory);
HRESULT give_text(BSTR *out, const WCHAR *text);

/* ---- object.c: what all objects begin with ---- */

typedef struct thing thing;

typedef struct {
	/* The interfaces it answers to, the last of them its own, and their members by name. */
	const IID *faces[4];
	const member *members;
	int count;
	void (*end)(thing *self);
} thing_kind;

struct thing {
	const void *methods;
	LONG references;
	const thing_kind *kind;
};

HRESULT WINAPI thing_QueryInterface(void *self, REFIID riid, void **out);
ULONG WINAPI thing_AddRef(void *self);
ULONG WINAPI thing_Release(void *self);
HRESULT WINAPI thing_GetTypeInfoCount(void *self, UINT *count);
HRESULT WINAPI thing_GetTypeInfo(void *self, UINT index, LCID locale, ITypeInfo **out);
HRESULT WINAPI thing_GetIDsOfNames(void *self, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids);
HRESULT WINAPI thing_Invoke(void *self, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info, UINT *wrong);
void *thing_new(SIZE_T size, const void *methods, const thing_kind *kind);

#define BASE \
	(void *)thing_QueryInterface, (void *)thing_AddRef, (void *)thing_Release, (void *)thing_GetTypeInfoCount, (void *)thing_GetTypeInfo, \
		(void *)thing_GetIDsOfNames, (void *)thing_Invoke

/* A list of objects a program walks through; it takes the references over. */
HRESULT list_objects(IDispatch **items, int count, IUnknown **out);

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
