/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The members of the firewall interfaces as netfw.h has them, for callers that go by name: the name, its place in the table of methods, what it
 * takes and what it gives. The letters are s for text, l for a number, b for a truth value, c for a byte, v for any value,
 * p for a place of one and u for an object. */
#ifndef RAVEN_HNETCFG_MEMBERS_H
#define RAVEN_HNETCFG_MEMBERS_H

typedef struct {
	const WCHAR *name;
	WORD place, kind;
	const char *takes;
	char gives;
} member;

static const __attribute__((unused)) member rule_members[] = {
	{L"Name", 7, DISPATCH_PROPERTYGET, "", 's'}, {L"Name", 8, DISPATCH_PROPERTYPUT, "s", 0}, {L"Description", 9, DISPATCH_PROPERTYGET, "", 's'},
	{L"Description", 10, DISPATCH_PROPERTYPUT, "s", 0}, {L"ApplicationName", 11, DISPATCH_PROPERTYGET, "", 's'},
	{L"ApplicationName", 12, DISPATCH_PROPERTYPUT, "s", 0}, {L"ServiceName", 13, DISPATCH_PROPERTYGET, "", 's'},
	{L"ServiceName", 14, DISPATCH_PROPERTYPUT, "s", 0}, {L"Protocol", 15, DISPATCH_PROPERTYGET, "", 'l'}, {L"Protocol", 16, DISPATCH_PROPERTYPUT, "l", 0},
	{L"LocalPorts", 17, DISPATCH_PROPERTYGET, "", 's'}, {L"LocalPorts", 18, DISPATCH_PROPERTYPUT, "s", 0},
	{L"RemotePorts", 19, DISPATCH_PROPERTYGET, "", 's'}, {L"RemotePorts", 20, DISPATCH_PROPERTYPUT, "s", 0},
	{L"LocalAddresses", 21, DISPATCH_PROPERTYGET, "", 's'}, {L"LocalAddresses", 22, DISPATCH_PROPERTYPUT, "s", 0},
	{L"RemoteAddresses", 23, DISPATCH_PROPERTYGET, "", 's'}, {L"RemoteAddresses", 24, DISPATCH_PROPERTYPUT, "s", 0},
	{L"IcmpTypesAndCodes", 25, DISPATCH_PROPERTYGET, "", 's'}, {L"IcmpTypesAndCodes", 26, DISPATCH_PROPERTYPUT, "s", 0},
	{L"Direction", 27, DISPATCH_PROPERTYGET, "", 'l'}, {L"Direction", 28, DISPATCH_PROPERTYPUT, "l", 0},
	{L"Interfaces", 29, DISPATCH_PROPERTYGET, "", 'v'}, {L"Interfaces", 30, DISPATCH_PROPERTYPUT, "v", 0},
	{L"InterfaceTypes", 31, DISPATCH_PROPERTYGET, "", 's'}, {L"InterfaceTypes", 32, DISPATCH_PROPERTYPUT, "s", 0},
	{L"Enabled", 33, DISPATCH_PROPERTYGET, "", 'b'}, {L"Enabled", 34, DISPATCH_PROPERTYPUT, "b", 0}, {L"Grouping", 35, DISPATCH_PROPERTYGET, "", 's'},
	{L"Grouping", 36, DISPATCH_PROPERTYPUT, "s", 0}, {L"Profiles", 37, DISPATCH_PROPERTYGET, "", 'l'}, {L"Profiles", 38, DISPATCH_PROPERTYPUT, "l", 0},
	{L"EdgeTraversal", 39, DISPATCH_PROPERTYGET, "", 'b'}, {L"EdgeTraversal", 40, DISPATCH_PROPERTYPUT, "b", 0},
	{L"Action", 41, DISPATCH_PROPERTYGET, "", 'l'}, {L"Action", 42, DISPATCH_PROPERTYPUT, "l", 0},
	{L"EdgeTraversalOptions", 43, DISPATCH_PROPERTYGET, "", 'l'}, {L"EdgeTraversalOptions", 44, DISPATCH_PROPERTYPUT, "l", 0},
	{L"LocalAppPackageId", 45, DISPATCH_PROPERTYGET, "", 's'}, {L"LocalAppPackageId", 46, DISPATCH_PROPERTYPUT, "s", 0},
	{L"LocalUserOwner", 47, DISPATCH_PROPERTYGET, "", 's'}, {L"LocalUserOwner", 48, DISPATCH_PROPERTYPUT, "s", 0},
	{L"LocalUserAuthorizedList", 49, DISPATCH_PROPERTYGET, "", 's'}, {L"LocalUserAuthorizedList", 50, DISPATCH_PROPERTYPUT, "s", 0},
	{L"RemoteUserAuthorizedList", 51, DISPATCH_PROPERTYGET, "", 's'}, {L"RemoteUserAuthorizedList", 52, DISPATCH_PROPERTYPUT, "s", 0},
	{L"RemoteMachineAuthorizedList", 53, DISPATCH_PROPERTYGET, "", 's'}, {L"RemoteMachineAuthorizedList", 54, DISPATCH_PROPERTYPUT, "s", 0},
	{L"SecureFlags", 55, DISPATCH_PROPERTYGET, "", 'l'}, {L"SecureFlags", 56, DISPATCH_PROPERTYPUT, "l", 0}};

static const __attribute__((unused)) member rules_members[] = {
	{L"Count", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"Add", 8, DISPATCH_METHOD, "u", 0}, {L"Remove", 9, DISPATCH_METHOD, "s", 0},
	{L"Item", 10, DISPATCH_METHOD, "s", 'u'}, {L"_NewEnum", 11, DISPATCH_PROPERTYGET, "", 'u'}};

static const __attribute__((unused)) member servicerestriction_members[] = {
	{L"RestrictService", 7, DISPATCH_METHOD, "ssbb", 0}, {L"ServiceRestricted", 8, DISPATCH_METHOD, "ss", 'b'},
	{L"Rules", 9, DISPATCH_PROPERTYGET, "", 'u'}};

static const __attribute__((unused)) member policy2_members[] = {
	{L"CurrentProfileTypes", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"FirewallEnabled", 8, DISPATCH_PROPERTYGET, "l", 'b'},
	{L"FirewallEnabled", 9, DISPATCH_PROPERTYPUT, "lb", 0}, {L"ExcludedInterfaces", 10, DISPATCH_PROPERTYGET, "l", 'v'},
	{L"ExcludedInterfaces", 11, DISPATCH_PROPERTYPUT, "lv", 0}, {L"BlockAllInboundTraffic", 12, DISPATCH_PROPERTYGET, "l", 'b'},
	{L"BlockAllInboundTraffic", 13, DISPATCH_PROPERTYPUT, "lb", 0}, {L"NotificationsDisabled", 14, DISPATCH_PROPERTYGET, "l", 'b'},
	{L"NotificationsDisabled", 15, DISPATCH_PROPERTYPUT, "lb", 0}, {L"UnicastResponsesToMulticastBroadcastDisabled", 16, DISPATCH_PROPERTYGET, "l", 'b'},
	{L"UnicastResponsesToMulticastBroadcastDisabled", 17, DISPATCH_PROPERTYPUT, "lb", 0}, {L"Rules", 18, DISPATCH_PROPERTYGET, "", 'u'},
	{L"ServiceRestriction", 19, DISPATCH_PROPERTYGET, "", 'u'}, {L"EnableRuleGroup", 20, DISPATCH_METHOD, "lsb", 0},
	{L"IsRuleGroupEnabled", 21, DISPATCH_METHOD, "ls", 'b'}, {L"RestoreLocalFirewallDefaults", 22, DISPATCH_METHOD, "", 0},
	{L"DefaultInboundAction", 23, DISPATCH_PROPERTYGET, "l", 'l'}, {L"DefaultInboundAction", 24, DISPATCH_PROPERTYPUT, "ll", 0},
	{L"DefaultOutboundAction", 25, DISPATCH_PROPERTYGET, "l", 'l'}, {L"DefaultOutboundAction", 26, DISPATCH_PROPERTYPUT, "ll", 0},
	{L"IsRuleGroupCurrentlyEnabled", 27, DISPATCH_PROPERTYGET, "s", 'b'}, {L"LocalPolicyModifyState", 28, DISPATCH_PROPERTYGET, "", 'l'}};

static const __attribute__((unused)) member mgr_members[] = {
	{L"LocalPolicy", 7, DISPATCH_PROPERTYGET, "", 'u'}, {L"CurrentProfileType", 8, DISPATCH_PROPERTYGET, "", 'l'},
	{L"RestoreDefaults", 9, DISPATCH_METHOD, "", 0}, {L"IsPortAllowed", 10, DISPATCH_METHOD, "sllslpp", 0},
	{L"IsIcmpTypeAllowed", 11, DISPATCH_METHOD, "lscpp", 0}};

static const __attribute__((unused)) member policy_members[] = {
	{L"CurrentProfile", 7, DISPATCH_PROPERTYGET, "", 'u'}, {L"GetProfileByType", 8, DISPATCH_METHOD, "l", 'u'}};

static const __attribute__((unused)) member profile_members[] = {
	{L"Type", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"FirewallEnabled", 8, DISPATCH_PROPERTYGET, "", 'b'},
	{L"FirewallEnabled", 9, DISPATCH_PROPERTYPUT, "b", 0}, {L"ExceptionsNotAllowed", 10, DISPATCH_PROPERTYGET, "", 'b'},
	{L"ExceptionsNotAllowed", 11, DISPATCH_PROPERTYPUT, "b", 0}, {L"NotificationsDisabled", 12, DISPATCH_PROPERTYGET, "", 'b'},
	{L"NotificationsDisabled", 13, DISPATCH_PROPERTYPUT, "b", 0}, {L"UnicastResponsesToMulticastBroadcastDisabled", 14, DISPATCH_PROPERTYGET, "", 'b'},
	{L"UnicastResponsesToMulticastBroadcastDisabled", 15, DISPATCH_PROPERTYPUT, "b", 0}, {L"RemoteAdminSettings", 16, DISPATCH_PROPERTYGET, "", 'u'},
	{L"IcmpSettings", 17, DISPATCH_PROPERTYGET, "", 'u'}, {L"GloballyOpenPorts", 18, DISPATCH_PROPERTYGET, "", 'u'},
	{L"Services", 19, DISPATCH_PROPERTYGET, "", 'u'}, {L"AuthorizedApplications", 20, DISPATCH_PROPERTYGET, "", 'u'}};

static const __attribute__((unused)) member authorizedapplication_members[] = {
	{L"Name", 7, DISPATCH_PROPERTYGET, "", 's'}, {L"Name", 8, DISPATCH_PROPERTYPUT, "s", 0}, {L"ProcessImageFileName", 9, DISPATCH_PROPERTYGET, "", 's'},
	{L"ProcessImageFileName", 10, DISPATCH_PROPERTYPUT, "s", 0}, {L"IpVersion", 11, DISPATCH_PROPERTYGET, "", 'l'},
	{L"IpVersion", 12, DISPATCH_PROPERTYPUT, "l", 0}, {L"Scope", 13, DISPATCH_PROPERTYGET, "", 'l'}, {L"Scope", 14, DISPATCH_PROPERTYPUT, "l", 0},
	{L"RemoteAddresses", 15, DISPATCH_PROPERTYGET, "", 's'}, {L"RemoteAddresses", 16, DISPATCH_PROPERTYPUT, "s", 0},
	{L"Enabled", 17, DISPATCH_PROPERTYGET, "", 'b'}, {L"Enabled", 18, DISPATCH_PROPERTYPUT, "b", 0}};

static const __attribute__((unused)) member authorizedapplications_members[] = {
	{L"Count", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"Add", 8, DISPATCH_METHOD, "u", 0}, {L"Remove", 9, DISPATCH_METHOD, "s", 0},
	{L"Item", 10, DISPATCH_METHOD, "s", 'u'}, {L"_NewEnum", 11, DISPATCH_PROPERTYGET, "", 'u'}};

static const __attribute__((unused)) member openport_members[] = {
	{L"Name", 7, DISPATCH_PROPERTYGET, "", 's'}, {L"Name", 8, DISPATCH_PROPERTYPUT, "s", 0}, {L"IpVersion", 9, DISPATCH_PROPERTYGET, "", 'l'},
	{L"IpVersion", 10, DISPATCH_PROPERTYPUT, "l", 0}, {L"Protocol", 11, DISPATCH_PROPERTYGET, "", 'l'}, {L"Protocol", 12, DISPATCH_PROPERTYPUT, "l", 0},
	{L"Port", 13, DISPATCH_PROPERTYGET, "", 'l'}, {L"Port", 14, DISPATCH_PROPERTYPUT, "l", 0}, {L"Scope", 15, DISPATCH_PROPERTYGET, "", 'l'},
	{L"Scope", 16, DISPATCH_PROPERTYPUT, "l", 0}, {L"RemoteAddresses", 17, DISPATCH_PROPERTYGET, "", 's'},
	{L"RemoteAddresses", 18, DISPATCH_PROPERTYPUT, "s", 0}, {L"Enabled", 19, DISPATCH_PROPERTYGET, "", 'b'},
	{L"Enabled", 20, DISPATCH_PROPERTYPUT, "b", 0}, {L"BuiltIn", 21, DISPATCH_PROPERTYGET, "", 'b'}};

static const __attribute__((unused)) member openports_members[] = {
	{L"Count", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"Add", 8, DISPATCH_METHOD, "u", 0}, {L"Remove", 9, DISPATCH_METHOD, "ll", 0},
	{L"Item", 10, DISPATCH_METHOD, "ll", 'u'}, {L"_NewEnum", 11, DISPATCH_PROPERTYGET, "", 'u'}};

static const __attribute__((unused)) member service_members[] = {
	{L"Name", 7, DISPATCH_PROPERTYGET, "", 's'}, {L"Type", 8, DISPATCH_PROPERTYGET, "", 'l'}, {L"Customized", 9, DISPATCH_PROPERTYGET, "", 'b'},
	{L"IpVersion", 10, DISPATCH_PROPERTYGET, "", 'l'}, {L"IpVersion", 11, DISPATCH_PROPERTYPUT, "l", 0}, {L"Scope", 12, DISPATCH_PROPERTYGET, "", 'l'},
	{L"Scope", 13, DISPATCH_PROPERTYPUT, "l", 0}, {L"RemoteAddresses", 14, DISPATCH_PROPERTYGET, "", 's'},
	{L"RemoteAddresses", 15, DISPATCH_PROPERTYPUT, "s", 0}, {L"Enabled", 16, DISPATCH_PROPERTYGET, "", 'b'},
	{L"Enabled", 17, DISPATCH_PROPERTYPUT, "b", 0}, {L"GloballyOpenPorts", 18, DISPATCH_PROPERTYGET, "", 'u'}};

static const __attribute__((unused)) member services_members[] = {
	{L"Count", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"Item", 8, DISPATCH_METHOD, "l", 'u'}, {L"_NewEnum", 9, DISPATCH_PROPERTYGET, "", 'u'}};

static const __attribute__((unused)) member icmpsettings_members[] = {
	{L"AllowOutboundDestinationUnreachable", 7, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowOutboundDestinationUnreachable", 8, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowRedirect", 9, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowRedirect", 10, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowInboundEchoRequest", 11, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowInboundEchoRequest", 12, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowOutboundTimeExceeded", 13, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowOutboundTimeExceeded", 14, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowOutboundParameterProblem", 15, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowOutboundParameterProblem", 16, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowOutboundSourceQuench", 17, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowOutboundSourceQuench", 18, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowInboundRouterRequest", 19, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowInboundRouterRequest", 20, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowInboundTimestampRequest", 21, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowInboundTimestampRequest", 22, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowInboundMaskRequest", 23, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowInboundMaskRequest", 24, DISPATCH_PROPERTYPUT, "b", 0},
	{L"AllowOutboundPacketTooBig", 25, DISPATCH_PROPERTYGET, "", 'b'}, {L"AllowOutboundPacketTooBig", 26, DISPATCH_PROPERTYPUT, "b", 0}};

static const __attribute__((unused)) member remoteadminsettings_members[] = {
	{L"IpVersion", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"IpVersion", 8, DISPATCH_PROPERTYPUT, "l", 0}, {L"Scope", 9, DISPATCH_PROPERTYGET, "", 'l'},
	{L"Scope", 10, DISPATCH_PROPERTYPUT, "l", 0}, {L"RemoteAddresses", 11, DISPATCH_PROPERTYGET, "", 's'},
	{L"RemoteAddresses", 12, DISPATCH_PROPERTYPUT, "s", 0}, {L"Enabled", 13, DISPATCH_PROPERTYGET, "", 'b'},
	{L"Enabled", 14, DISPATCH_PROPERTYPUT, "b", 0}};

static const __attribute__((unused)) member product_members[] = {
	{L"RuleCategories", 7, DISPATCH_PROPERTYGET, "", 'v'}, {L"RuleCategories", 8, DISPATCH_PROPERTYPUT, "v", 0},
	{L"DisplayName", 9, DISPATCH_PROPERTYGET, "", 's'}, {L"DisplayName", 10, DISPATCH_PROPERTYPUT, "s", 0},
	{L"PathToSignedProductExe", 11, DISPATCH_PROPERTYGET, "", 's'}};

static const __attribute__((unused)) member products_members[] = {
	{L"Count", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"Register", 8, DISPATCH_METHOD, "u", 'u'}, {L"Item", 9, DISPATCH_METHOD, "l", 'u'},
	{L"_NewEnum", 10, DISPATCH_PROPERTYGET, "", 'u'}};

#endif
