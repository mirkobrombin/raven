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

static HRESULT WINAPI exception_get_Scope(void *face, NET_FW_SCOPE *out) { return *out = scope_of(SELF->addresses), S_OK; }

/* A scope of one's own comes by its addresses. */
static HRESULT WINAPI exception_put_Scope(void *face, NET_FW_SCOPE scope)
{
	if (scope != NET_FW_SCOPE_ALL && scope != NET_FW_SCOPE_LOCAL_SUBNET)
		return E_INVALIDARG;
	SysFreeString(SELF->addresses);
	SELF->addresses = SysAllocString(scope == NET_FW_SCOPE_ALL ? L"*" : L"LocalSubnet");
	return changed(SELF);
}

static HRESULT WINAPI exception_get_RemoteAddresses(void *face, BSTR *out)
{
	return give_text(out, SELF->addresses && *SELF->addresses ? SELF->addresses : L"*");
}

static HRESULT WINAPI exception_put_RemoteAddresses(void *face, BSTR text) { return put_text(SELF, &SELF->addresses, text); }
static HRESULT WINAPI exception_get_Enabled(void *face, VARIANT_BOOL *out) { return *out = SELF->enabled ? VARIANT_TRUE : VARIANT_FALSE, S_OK; }

static HRESULT WINAPI exception_put_Enabled(void *face, VARIANT_BOOL enabled)
{
	SELF->enabled = enabled != VARIANT_FALSE;
	return changed(SELF);
}

static HRESULT WINAPI exception_get_BuiltIn(void *face, VARIANT_BOOL *out) { return *out = VARIANT_FALSE, S_OK; }
static HRESULT WINAPI service_get_Type(void *face, NET_FW_SERVICE_TYPE *out) { return *out = SELF->type, S_OK; }
static HRESULT WINAPI service_get_Ports(void *face, INetFwOpenPorts **out);

#define BOTH(name) (void *)exception_get_##name, (void *)exception_put_##name

static void *const program_methods[] = {BASE, BOTH(Name), BOTH(Image), BOTH(IpVersion), BOTH(Scope), BOTH(RemoteAddresses), BOTH(Enabled)};
static void *const port_methods[] = {BASE, BOTH(Name), BOTH(IpVersion), BOTH(Protocol), BOTH(Port), BOTH(Scope), BOTH(RemoteAddresses), BOTH(Enabled),
	(void *)exception_get_BuiltIn};
static void *const service_methods[] = {BASE, (void *)exception_get_Name, (void *)service_get_Type, (void *)exception_get_BuiltIn, BOTH(IpVersion), BOTH(Scope),
	BOTH(RemoteAddresses), BOTH(Enabled), (void *)service_get_Ports};
static void *const administration_methods[] = {BASE, BOTH(IpVersion), BOTH(Scope), BOTH(RemoteAddresses), BOTH(Enabled)};

static const thing_kind program_kind = {{&IID_INetFwAuthorizedApplication}, authorizedapplication_members, ARRAYSIZE(authorizedapplication_members), exception_end, .type = L"INetFwAuthorizedApplication"};
static const thing_kind port_kind = {{&IID_INetFwOpenPort}, openport_members, ARRAYSIZE(openport_members), exception_end, .type = L"INetFwOpenPort"};
static const thing_kind service_kind = {{&IID_INetFwService}, service_members, ARRAYSIZE(service_members), exception_end, .type = L"INetFwService"};
static const thing_kind administration_kind = {{&IID_INetFwRemoteAdminSettings}, remoteadminsettings_members, ARRAYSIZE(remoteadminsettings_members), exception_end, .type = L"INetFwRemoteAdminSettings"};

static exception *exception_new(int kind)
{
	static const thing_kind *const kinds[] = {&program_kind, &port_kind, &service_kind, &administration_kind};
	static void *const *const methods[] = {program_methods, port_methods, service_methods, administration_methods};
	exception *const made = thing_new(sizeof *made, methods[kind], kinds[kind]);
	if (made) {
		made->kind = kind;
		made->version = NET_FW_IP_VERSION_ANY;
		made->protocol = NET_FW_IP_PROTOCOL_TCP;
		made->enabled = kind == A_PROGRAM || kind == A_PORT;
	}
	return made;
}

HRESULT application_create(IDispatch **out) { return (*out = (IDispatch *)exception_new(A_PROGRAM)) ? S_OK : E_OUTOFMEMORY; }
HRESULT port_create(IDispatch **out) { return (*out = (IDispatch *)exception_new(A_PORT)) ? S_OK : E_OUTOFMEMORY; }

static exception *service_new(int type)
{
	static const WCHAR *const names[] = {L"File and Printer Sharing", L"UPnP Framework", L"Remote Desktop"};
	exception *const made = exception_new(A_SERVICE);
	if (made) {
		made->type = type;
		made->name = SysAllocString(names[type]);
		made->addresses = SysAllocString(type == NET_FW_SERVICE_REMOTE_DESKTOP ? L"*" : L"LocalSubnet");
		made->enabled = profile_flag(CURRENT_PROFILE, part_of(made), L"Enabled", FALSE);
		made->stored = TRUE;
	}
	return made;
}

/* ---- the lists of them ---- */

typedef struct {
	thing base;
	int kind;
	/* The service whose ports they are, or -1 for those programs opened. */
	int service;
} exception_list;

static exception *exception_of(const rule *from, int kind)
{
	exception *const made = exception_new(kind);
	if (!made)
		return NULL;
	made->name = SysAllocString(from->texts[RULE_NAME]);
	made->image = SysAllocString(from->texts[RULE_APPLICATION]);
	made->addresses = SysAllocString(from->texts[RULE_REMOTE_ADDRESSES]);
	made->protocol = from->protocol;
	made->port = kind == A_PORT ? StrToIntW(from->texts[RULE_LOCAL_PORTS]) : 0;
	made->enabled = from->enabled;
	made->stored = TRUE;
	return made;
}

static int list_ports_of(int service, exception **out)
{
	static const struct {
		int service;
		LONG port, protocol;
		const WCHAR *name;
	} fixed[] = {{NET_FW_SERVICE_FILE_AND_PRINT, 139, NET_FW_IP_PROTOCOL_TCP, L"NetBIOS Session Service"},
		{NET_FW_SERVICE_FILE_AND_PRINT, 445, NET_FW_IP_PROTOCOL_TCP, L"SMB over TCP"},
		{NET_FW_SERVICE_FILE_AND_PRINT, 137, NET_FW_IP_PROTOCOL_UDP, L"NetBIOS Name Service"},
		{NET_FW_SERVICE_FILE_AND_PRINT, 138, NET_FW_IP_PROTOCOL_UDP, L"NetBIOS Datagram Service"},
		{NET_FW_SERVICE_UPNP, 1900, NET_FW_IP_PROTOCOL_UDP, L"SSDP Component of UPnP Framework"},
		{NET_FW_SERVICE_UPNP, 2869, NET_FW_IP_PROTOCOL_TCP, L"UPnP Framework over TCP"},
		{NET_FW_SERVICE_REMOTE_DESKTOP, 3389, NET_FW_IP_PROTOCOL_TCP, L"Remote Desktop"}};
	int index, count = 0;
	for (index = 0; index < (int)ARRAYSIZE(fixed); ++index)
		if (fixed[index].service == service && (out[count] = exception_new(A_PORT))) {
			out[count]->name = SysAllocString(fixed[index].name);
			out[count]->port = fixed[index].port;
			out[count]->protocol = fixed[index].protocol;
			out[count]->enabled = profile_flag(CURRENT_PROFILE, service == NET_FW_SERVICE_FILE_AND_PRINT ? L"Services\\FileAndPrint" :
				service == NET_FW_SERVICE_UPNP ? L"Services\\UPnPFramework" : L"Services\\RemoteDesktop", L"Enabled", FALSE);
			++count;
		}
	return count;
}

/* All there are, each program and each port once. */
static int list_all(const exception_list *self, exception ***out)
{
	rule **all = NULL;
	int count = 0, rules = 0, index, before;
	if (self->kind == A_PORT && self->service >= 0) {
		if (!(*out = allocate(8 * sizeof **out)))
			return 0;
		return list_ports_of(self->service, *out);
	}
	if (self->kind == A_SERVICE) {
		if ((*out = allocate(4 * sizeof **out)))
			for (index = 0; index < 3; ++index)
				if (((*out)[count] = service_new(index)))
					++count;
		return count;
	}
	rules = rules_read(RULES_KEY, &all);
	*out = allocate((rules + 1) * sizeof **out);
	for (index = 0; *out && index < rules; ++index) {
		exception *made;
		if (!stands_for(all[index], self->kind, NULL, 0, 0) || !(made = exception_of(all[index], self->kind)))
			continue;
		for (before = 0; before < count; ++before)
			if (self->kind == A_PROGRAM ? !lstrcmpiW((*out)[before]->image, made->image) : (*out)[before]->port == made->port && (*out)[before]->protocol == made->protocol)
				break;
		if (before < count)
			thing_Release(made);
		else
			(*out)[count++] = made;
	}
	rules_free(all, rules);
	return count;
}

static void let_go(exception **all, int count)
{
	while (count--)
		if (all[count])
			thing_Release(all[count]);
	release_memory(all);
}

static HRESULT WINAPI list_get_Count(void *face, LONG *out)
{
	exception **all;
	*out = list_all(face, &all);
	let_go(all, *out);
	return S_OK;
}

static HRESULT WINAPI list_get__NewEnum(void *face, IUnknown **out)
{
	exception **all;
	const int count = list_all(face, &all);
	return list_objects((IDispatch **)all, count, out);
}

static BOOL meant(const exception *each, const WCHAR *image, LONG port, LONG protocol)
{
	return image ? !lstrcmpiW(each->image, image) : each->port == port && each->protocol == protocol;
}

static HRESULT find(const exception_list *list, const WCHAR *image, LONG port, LONG protocol, void **out)
{
	exception **all;
	const int count = list_all(list, &all);
	int index;
	*out = NULL;
	for (index = 0; !*out && index < count; ++index)
		if (meant(all[index], image, port, protocol)) {
			*out = all[index];
			all[index] = NULL;
		}
	let_go(all, count);
	return *out ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static HRESULT take_out(int kind, const WCHAR *image, LONG port, LONG protocol)
{
	rule **all;
	const int count = rules_read(RULES_KEY, &all);
	HRESULT status = S_OK;
	int index;
	for (index = 0; SUCCEEDED(status) && index < count; ++index)
		if (stands_for(all[index], kind, image, port, protocol))
			status = rule_remove(all[index]);
	rules_free(all, count);
	return status;
}

static HRESULT WINAPI programs_Add(void *face, INetFwAuthorizedApplication *given)
{
	INetFwAuthorizedApplication *asked;
	exception *own;
	HRESULT status;
	if (!given || FAILED(IUnknown_QueryInterface((IUnknown *)given, &IID_INetFwAuthorizedApplication, (void **)&asked)))
		return E_INVALIDARG;
	own = asked->lpVtbl == (const void *)program_methods ? (exception *)asked : NULL;
	/* The name and the program are what it cannot do without. */
	status = own && own->name && own->image ? store(own) : E_INVALIDARG;
	INetFwAuthorizedApplication_Release(asked);
	return status;
}

static HRESULT WINAPI programs_Remove(void *face, BSTR image) { return image && *image ? take_out(A_PROGRAM, image, 0, 0) : E_INVALIDARG; }

static HRESULT WINAPI programs_Item(void *face, BSTR image, INetFwAuthorizedApplication **out)
{
	*out = NULL;
	return image && *image ? find(face, image, 0, 0, (void **)out) : E_INVALIDARG;
}

static HRESULT WINAPI ports_Add(void *face, INetFwOpenPort *given)
{
	INetFwOpenPort *asked;
	exception *own;
	HRESULT status;
	if (((exception_list *)face)->service >= 0)
		return E_ACCESSDENIED;
	if (!given || FAILED(IUnknown_QueryInterface((IUnknown *)given, &IID_INetFwOpenPort, (void **)&asked)))
		return E_INVALIDARG;
	own = asked->lpVtbl == (const void *)port_methods ? (exception *)asked : NULL;
	status = own && own->name && own->port ? store(own) : E_INVALIDARG;
	INetFwOpenPort_Release(asked);
	return status;
}

static HRESULT WINAPI ports_Remove(void *face, LONG port, NET_FW_IP_PROTOCOL protocol)
{
	return ((exception_list *)face)->service >= 0 ? E_ACCESSDENIED : port > 0 && port < 65536 ? take_out(A_PORT, NULL, port, protocol) : E_INVALIDARG;
}

static HRESULT WINAPI ports_Item(void *face, LONG port, NET_FW_IP_PROTOCOL protocol, INetFwOpenPort **out) { return find(face, NULL, port, protocol, (void **)out); }

static HRESULT WINAPI services_Item(void *face, NET_FW_SERVICE_TYPE type, INetFwService **out)
{
	*out = NULL;
	if (type < 0 || type > NET_FW_SERVICE_REMOTE_DESKTOP)
		return E_INVALIDARG;
	*out = (INetFwService *)service_new(type);
	return *out ? S_OK : E_OUTOFMEMORY;
}

static void *const programs_methods[] = {BASE, (void *)list_get_Count, (void *)programs_Add, (void *)programs_Remove, (void *)programs_Item, (void *)list_get__NewEnum};
static void *const ports_methods[] = {BASE, (void *)list_get_Count, (void *)ports_Add, (void *)ports_Remove, (void *)ports_Item, (void *)list_get__NewEnum};
static void *const services_methods[] = {BASE, (void *)list_get_Count, (void *)services_Item, (void *)list_get__NewEnum};

static const thing_kind programs_kind = {{&IID_INetFwAuthorizedApplications}, authorizedapplications_members, ARRAYSIZE(authorizedapplications_members), NULL, .type = L"INetFwAuthorizedApplications"};
static const thing_kind ports_kind = {{&IID_INetFwOpenPorts}, openports_members, ARRAYSIZE(openports_members), NULL, .type = L"INetFwOpenPorts"};
static const thing_kind services_kind = {{&IID_INetFwServices}, services_members, ARRAYSIZE(services_members), NULL, .type = L"INetFwServices"};

static HRESULT list_create(int kind, int service, void **out)
{
	exception_list *const made = thing_new(sizeof *made, kind == A_PROGRAM ? programs_methods : kind == A_PORT ? ports_methods : services_methods,
		kind == A_PROGRAM ? &programs_kind : kind == A_PORT ? &ports_kind : &services_kind);
	if ((*out = made)) {
		made->kind = kind;
		made->service = service;
	}
	return made ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI service_get_Ports(void *face, INetFwOpenPorts **out) { return list_create(A_PORT, SELF->type, (void **)out); }

/* ---- the messages of the network itself ---- */

typedef struct {
	thing base;
	LONG profile;
} of_profile;

#define PROFILE (((of_profile *)face)->profile)

#define ICMP_MEMBER(name) \
	static HRESULT WINAPI icmp_get_##name(void *face, VARIANT_BOOL *out) \
	{ \
		*out = profile_flag(PROFILE, L"IcmpSettings", L"" #name, FALSE) ? VARIANT_TRUE : VARIANT_FALSE; \
		return S_OK; \
	} \
	static HRESULT WINAPI icmp_put_##name(void *face, VARIANT_BOOL allow) { return set_profile_flag(PROFILE, L"IcmpSettings", L"" #name, allow != VARIANT_FALSE); }

ICMP_MEMBER(AllowOutboundDestinationUnreachable)
ICMP_MEMBER(AllowRedirect)
ICMP_MEMBER(AllowInboundEchoRequest)
ICMP_MEMBER(AllowOutboundTimeExceeded)
ICMP_MEMBER(AllowOutboundParameterProblem)
ICMP_MEMBER(AllowOutboundSourceQuench)
ICMP_MEMBER(AllowInboundRouterRequest)
ICMP_MEMBER(AllowInboundTimestampRequest)
ICMP_MEMBER(AllowInboundMaskRequest)
ICMP_MEMBER(AllowOutboundPacketTooBig)

#define ICMP(name) (void *)icmp_get_##name, (void *)icmp_put_##name

static void *const icmp_methods[] = {BASE, ICMP(AllowOutboundDestinationUnreachable), ICMP(AllowRedirect), ICMP(AllowInboundEchoRequest),
	ICMP(AllowOutboundTimeExceeded), ICMP(AllowOutboundParameterProblem), ICMP(AllowOutboundSourceQuench), ICMP(AllowInboundRouterRequest),
	ICMP(AllowInboundTimestampRequest), ICMP(AllowInboundMaskRequest), ICMP(AllowOutboundPacketTooBig)};
static const thing_kind icmp_kind = {{&IID_INetFwIcmpSettings}, icmpsettings_members, ARRAYSIZE(icmpsettings_members), NULL, .type = L"INetFwIcmpSettings"};

/* ---- INetFwProfile, INetFwPolicy and INetFwMgr ---- */

static HRESULT of_profile_new(const void *methods, const thing_kind *kind, LONG profile, void **out)
{
	of_profile *const made = thing_new(sizeof *made, methods, kind);
	if ((*out = made))
		made->profile = profile;
	return made ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI profile_get_Type(void *face, NET_FW_PROFILE_TYPE *out)
{
	return *out = PROFILE == NET_FW_PROFILE2_DOMAIN ? NET_FW_PROFILE_DOMAIN : NET_FW_PROFILE_STANDARD, S_OK;
}

#define PROFILE_MEMBER(member, value, otherwise) \
	static HRESULT WINAPI profile_get_##member(void *face, VARIANT_BOOL *out) \
	{ \
		return *out = profile_flag(PROFILE, NULL, value, otherwise) ? VARIANT_TRUE : VARIANT_FALSE, S_OK; \
	} \
	static HRESULT WINAPI profile_put_##member(void *face, VARIANT_BOOL set) { return set_profile_flag(PROFILE, NULL, value, set != VARIANT_FALSE); }

PROFILE_MEMBER(FirewallEnabled, L"EnableFirewall", TRUE)
PROFILE_MEMBER(ExceptionsNotAllowed, L"DoNotAllowExceptions", FALSE)
PROFILE_MEMBER(NotificationsDisabled, L"DisableNotifications", FALSE)
PROFILE_MEMBER(UnicastDisabled, L"DisableUnicastResponsesToMulticastBroadcast", FALSE)

static HRESULT WINAPI profile_get_RemoteAdminSettings(void *face, INetFwRemoteAdminSettings **out)
{
	exception *const made = exception_new(REMOTE_ADMINISTRATION);
	if (made) {
		made->enabled = profile_flag(PROFILE, part_of(made), L"Enabled", FALSE);
		made->stored = TRUE;
	}
	*out = (INetFwRemoteAdminSettings *)made;
	return made ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI profile_get_IcmpSettings(void *face, INetFwIcmpSettings **out) { return of_profile_new(icmp_methods, &icmp_kind, PROFILE, (void **)out); }
static HRESULT WINAPI profile_get_GloballyOpenPorts(void *face, INetFwOpenPorts **out) { return list_create(A_PORT, -1, (void **)out); }
static HRESULT WINAPI profile_get_Services(void *face, INetFwServices **out) { return list_create(A_SERVICE, -1, (void **)out); }
static HRESULT WINAPI profile_get_AuthorizedApplications(void *face, INetFwAuthorizedApplications **out) { return list_create(A_PROGRAM, -1, (void **)out); }

#define FLAG(name) (void *)profile_get_##name, (void *)profile_put_##name

static void *const profile_methods[] = {BASE, (void *)profile_get_Type, FLAG(FirewallEnabled), FLAG(ExceptionsNotAllowed), FLAG(NotificationsDisabled),
	FLAG(UnicastDisabled), (void *)profile_get_RemoteAdminSettings, (void *)profile_get_IcmpSettings, (void *)profile_get_GloballyOpenPorts,
	(void *)profile_get_Services, (void *)profile_get_AuthorizedApplications};
static const thing_kind profile_kind = {{&IID_INetFwProfile}, profile_members, ARRAYSIZE(profile_members), NULL, .type = L"INetFwProfile"};

static HRESULT WINAPI policy_get_CurrentProfile(void *face, INetFwProfile **out) { return of_profile_new(profile_methods, &profile_kind, CURRENT_PROFILE, (void **)out); }

static HRESULT WINAPI policy_GetProfileByType(void *face, NET_FW_PROFILE_TYPE type, INetFwProfile **out)
{
	*out = NULL;
	if (type < NET_FW_PROFILE_DOMAIN || type >= NET_FW_PROFILE_TYPE_MAX)
		return E_INVALIDARG;
	return of_profile_new(profile_methods, &profile_kind, type == NET_FW_PROFILE_DOMAIN ? NET_FW_PROFILE2_DOMAIN : CURRENT_PROFILE, (void **)out);
}

static void *const policy_methods[] = {BASE, (void *)policy_get_CurrentProfile, (void *)policy_GetProfileByType};
static const thing_kind policy_kind = {{&IID_INetFwPolicy}, policy_members, ARRAYSIZE(policy_members), NULL, .type = L"INetFwPolicy"};

static HRESULT WINAPI manager_get_LocalPolicy(void *face, INetFwPolicy **out)
{
	*out = thing_new(sizeof(thing), policy_methods, &policy_kind);
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI manager_get_CurrentProfileType(void *face, NET_FW_PROFILE_TYPE *out) { return *out = NET_FW_PROFILE_STANDARD, S_OK; }
static HRESULT WINAPI manager_RestoreDefaults(void *face) { return restore_defaults(); }

static void answer(VARIANT *out, BOOL value)
{
	VariantInit(out);
	out->vt = VT_BOOL;
	out->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
}

/* A port is open to a program when the firewall is off or a rule lets one of the two through. */
static HRESULT WINAPI manager_IsPortAllowed(void *face, BSTR image, NET_FW_IP_VERSION version, LONG port, BSTR address, NET_FW_IP_PROTOCOL protocol, VARIANT *allowed,
	VARIANT *restricted)
{
	BOOL open = !profile_flag(CURRENT_PROFILE, NULL, L"EnableFirewall", TRUE), narrow = FALSE;
	rule **all;
	int count, index;
	if (!allowed || !restricted)
		return E_POINTER;
	if (port < 0 || port > 65535 || version < NET_FW_IP_VERSION_V4 || version >= NET_FW_IP_VERSION_MAX)
		return E_INVALIDARG;
	count = open || profile_flag(CURRENT_PROFILE, NULL, L"DoNotAllowExceptions", FALSE) ? 0 : rules_read(RULES_KEY, &all);
	for (index = 0; index < count; ++index)
		if (all[index]->enabled && ((image && *image && stands_for(all[index], A_PROGRAM, image, 0, 0) && (all[index]->protocol == protocol || all[index]->protocol == NET_FW_IP_PROTOCOL_ANY)) ||
				(port && stands_for(all[index], A_PORT, NULL, port, protocol)))) {
			const BOOL some = scope_of(all[index]->texts[RULE_REMOTE_ADDRESSES]) != NET_FW_SCOPE_ALL;
			narrow = open ? narrow && some : some;
			open = TRUE;
		}
	if (count)
		rules_free(all, count);
	answer(allowed, open);
	answer(restricted, narrow);
	return S_OK;
}

static HRESULT WINAPI manager_IsIcmpTypeAllowed(void *face, NET_FW_IP_VERSION version, BSTR address, BYTE type, VARIANT *allowed, VARIANT *restricted)
{
	static const struct {
		BYTE type;
		const WCHAR *name;
	} known[] = {{3, L"AllowOutboundDestinationUnreachable"}, {4, L"AllowOutboundSourceQuench"}, {5, L"AllowRedirect"}, {8, L"AllowInboundEchoRequest"},
		{10, L"AllowInboundRouterRequest"}, {11, L"AllowOutboundTimeExceeded"}, {12, L"AllowOutboundParameterProblem"}, {13, L"AllowInboundTimestampRequest"},
		{17, L"AllowInboundMaskRequest"}};
	BOOL open = !profile_flag(CURRENT_PROFILE, NULL, L"EnableFirewall", TRUE);
	int index;
	if (!allowed || !restricted)
		return E_POINTER;
	for (index = 0; !open && index < (int)ARRAYSIZE(known); ++index)
		open = known[index].type == type && profile_flag(CURRENT_PROFILE, L"IcmpSettings", known[index].name, FALSE);
	answer(allowed, open);
	answer(restricted, FALSE);
	return S_OK;
}

static void *const manager_methods[] = {BASE, (void *)manager_get_LocalPolicy, (void *)manager_get_CurrentProfileType, (void *)manager_RestoreDefaults,
	(void *)manager_IsPortAllowed, (void *)manager_IsIcmpTypeAllowed};
static const thing_kind manager_kind = {{&IID_INetFwMgr}, mgr_members, ARRAYSIZE(mgr_members), NULL, .type = L"INetFwMgr"};

HRESULT manager_create(IDispatch **out)
{
	*out = thing_new(sizeof(thing), manager_methods, &manager_kind);
	return *out ? S_OK : E_OUTOFMEMORY;
}
