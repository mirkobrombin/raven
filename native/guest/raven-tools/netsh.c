/* netsh.exe: the parts of NETSH setups and scripts use, over the firewall's own objects: ADVFIREWALL FIREWALL ADD, SET, DELETE and SHOW RULE, ADVFIREWALL
   SET and SHOW a profile, the older FIREWALL context with ALLOWEDPROGRAM, PORTOPENING and OPMODE, and the rights to addresses of the HTTP server, HTTP ADD,
   DELETE and SHOW URLACL. The exit code is 0 on success and 1 otherwise. */

#define COBJMACROS
#include "tool.h"
#include <initguid.h>
#include <ole2.h>
#include <netfw.h>
#include <http.h>
#include <sddl.h>

/* The tool chain's enumeration has only the two with ports. */
#define NET_FW_IP_PROTOCOL_ANY 256

static INetFwPolicy2 *policy;
static INetFwRules *rules;

static void __attribute__((noreturn)) leave(const WCHAR *message, int code)
{
	say(message);
	say(L"\r\n");
	ExitProcess(code);
	__builtin_unreachable();
}

static void __attribute__((noreturn)) refuse(void)
{
	leave(L"\r\nA specified value is not valid.\r\n", 1);
}

static void check(HRESULT status)
{
	WCHAR *said = NULL;
	if (SUCCEEDED(status))
		return;
	if (status == E_INVALIDARG)
		refuse();
	if (!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)status, 0, (WCHAR *)&said, 0, NULL))
		leave(L"The request failed.", 1);
	leave(said, 1);
}

static void open_policy(void)
{
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	check(CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&policy));
	check(INetFwPolicy2_get_Rules(policy, &rules));
}

/* "name=value" and "name = value", from a place in the line on; the older context also takes the values in their order. */
static const WCHAR *value_of(const struct Arguments *arguments, DWORD from, const WCHAR *name)
{
	const DWORD size = length(name);
	for (DWORD index = from; index < arguments->count; ++index) {
		const WCHAR *const one = arguments->items[index];
		if (!starts(one, name))
			continue;
		if (one[size] == L'=')
			return one[size + 1] || index + 1 == arguments->count ? one + size + 1 : arguments->items[index + 1];
		if (!one[size] && index + 2 < arguments->count && equal(arguments->items[index + 1], L"="))
			return arguments->items[index + 2];
	}
	return NULL;
}

static VARIANT_BOOL yes(const WCHAR *text)
{
	if (equal(text, L"YES") || equal(text, L"ENABLE") || equal(text, L"ON") || equal(text, L"TRUE"))
		return VARIANT_TRUE;
	if (equal(text, L"NO") || equal(text, L"DISABLE") || equal(text, L"OFF") || equal(text, L"FALSE"))
		return VARIANT_FALSE;
	refuse();
}

static LONG profiles_of(const WCHAR *text)
{
	LONG made = 0;
	while (*text) {
		DWORD size = 0;
		while (text[size] && text[size] != L',')
			++size;
		WCHAR *const one = duplicate(text, size);
		if (equal(one, L"ANY"))
			made = NET_FW_PROFILE2_ALL;
		else if (equal(one, L"DOMAIN"))
			made |= NET_FW_PROFILE2_DOMAIN;
		else if (equal(one, L"PRIVATE"))
			made |= NET_FW_PROFILE2_PRIVATE;
		else if (equal(one, L"PUBLIC"))
			made |= NET_FW_PROFILE2_PUBLIC;
		else
			refuse();
		release(one);
		text += size + (text[size] == L',');
	}
	return made;
}

/* A number or one of the names, and with "icmpv4:8,any" the kinds of message too. */
static LONG protocol_of(const WCHAR *text, const WCHAR **kinds)
{
	ULONGLONG number;
	*kinds = NULL;
	if (equal(text, L"ANY"))
		return NET_FW_IP_PROTOCOL_ANY;
	if (equal(text, L"TCP"))
		return NET_FW_IP_PROTOCOL_TCP;
	if (equal(text, L"UDP"))
		return NET_FW_IP_PROTOCOL_UDP;
	if (starts(text, L"ICMPV4") || starts(text, L"ICMPV6")) {
		if (text[6] == L':')
			*kinds = text + 7;
		return folded(text[5]) == L'4' ? 1 : 58;
	}
	if (!read_number(text, &number) || number > 255)
		refuse();
	return (LONG)number;
}

/* What the line says of a rule, put into it. */
static void fill(INetFwRule *rule, const struct Arguments *arguments, DWORD from)
{
	const WCHAR *given, *kinds;
	if ((given = value_of(arguments, from, L"PROTOCOL"))) {
		check(INetFwRule_put_Protocol(rule, protocol_of(given, &kinds)));
		if (kinds) {
			WCHAR *const text = copy_of(kinds);
			for (DWORD index = 0; text[index]; ++index)
				if (text[index] == L',')
					text[index] = L':';
			if (!equal(kinds, L"ANY,ANY"))
				check(INetFwRule_put_IcmpTypesAndCodes(rule, SysAllocString(text)));
		}
	}
	if ((given = value_of(arguments, from, L"DIR")))
		check(equal(given, L"IN") || equal(given, L"OUT") ? INetFwRule_put_Direction(rule, equal(given, L"IN") ? NET_FW_RULE_DIR_IN : NET_FW_RULE_DIR_OUT) : E_INVALIDARG);
	if ((given = value_of(arguments, from, L"ACTION")))
		check(equal(given, L"ALLOW") || equal(given, L"BLOCK") || equal(given, L"BYPASS") ? INetFwRule_put_Action(rule, equal(given, L"BLOCK") ? NET_FW_ACTION_BLOCK : NET_FW_ACTION_ALLOW) : E_INVALIDARG);
	if ((given = value_of(arguments, from, L"PROGRAM"))) {
		WCHAR whole[MAX_PATH * 2];
		if (!ExpandEnvironmentStringsW(given, whole, MAX_PATH * 2))
			refuse();
		check(INetFwRule_put_ApplicationName(rule, SysAllocString(whole)));
	}
	if ((given = value_of(arguments, from, L"SERVICE")))
		check(INetFwRule_put_ServiceName(rule, equal(given, L"ANY") ? NULL : SysAllocString(given)));
	if ((given = value_of(arguments, from, L"DESCRIPTION")))
		check(INetFwRule_put_Description(rule, SysAllocString(given)));
	if ((given = value_of(arguments, from, L"GROUP")))
		check(INetFwRule_put_Grouping(rule, SysAllocString(given)));
	if ((given = value_of(arguments, from, L"PROFILE")))
		check(INetFwRule_put_Profiles(rule, profiles_of(given)));
	if ((given = value_of(arguments, from, L"LOCALPORT")))
		check(INetFwRule_put_LocalPorts(rule, SysAllocString(equal(given, L"ANY") ? L"" : given)));
	if ((given = value_of(arguments, from, L"REMOTEPORT")))
		check(INetFwRule_put_RemotePorts(rule, SysAllocString(equal(given, L"ANY") ? L"" : given)));
	if ((given = value_of(arguments, from, L"LOCALIP")))
		check(INetFwRule_put_LocalAddresses(rule, SysAllocString(equal(given, L"ANY") ? L"*" : given)));
	if ((given = value_of(arguments, from, L"REMOTEIP")))
		check(INetFwRule_put_RemoteAddresses(rule, SysAllocString(equal(given, L"ANY") ? L"*" : given)));
	if ((given = value_of(arguments, from, L"INTERFACETYPE")))
		check(INetFwRule_put_InterfaceTypes(rule, SysAllocString(equal(given, L"ANY") ? L"All" : given)));
	if ((given = value_of(arguments, from, L"EDGE")))
		check(INetFwRule_put_EdgeTraversal(rule, yes(given)));
	if ((given = value_of(arguments, from, L"ENABLE")))
		check(INetFwRule_put_Enabled(rule, yes(given)));
}

/* ---- the rules that match ---- */

typedef void (*rule_work)(INetFwRule *rule, void *context);

static BOOL same_text(HRESULT status, BSTR own, const WCHAR *asked)
{
	return SUCCEEDED(status) && equal(own ? own : L"", asked);
}

/* A rule answers to a name, "all" being any, and to what else the line says it is. */
static BOOL answers(INetFwRule *rule, const struct Arguments *arguments, DWORD from, DWORD until)
{
	const struct Arguments part = {arguments->items, until};
	const WCHAR *given, *kinds;
	BSTR name = NULL, program = NULL, ports = NULL;
	LONG number;
	NET_FW_RULE_DIRECTION direction;
	HRESULT status = INetFwRule_get_Name(rule, &name);
	if ((given = value_of(&part, from, L"NAME")) && !equal(given, L"ALL") && !same_text(status, name, given))
		return FALSE;
	status = INetFwRule_get_ApplicationName(rule, &program);
	if ((given = value_of(&part, from, L"PROGRAM")) && !same_text(status, program, given))
		return FALSE;
	status = INetFwRule_get_LocalPorts(rule, &ports);
	if ((given = value_of(&part, from, L"LOCALPORT")) && !equal(given, L"ANY") && !same_text(status, ports, given))
		return FALSE;
	if ((given = value_of(&part, from, L"PROTOCOL")) && (FAILED(INetFwRule_get_Protocol(rule, &number)) || number != protocol_of(given, &kinds)))
		return FALSE;
	if ((given = value_of(&part, from, L"DIR")) && (FAILED(INetFwRule_get_Direction(rule, &direction)) || (direction == NET_FW_RULE_DIR_IN) != equal(given, L"IN")))
		return FALSE;
	return TRUE;
}

static DWORD each_rule(const struct Arguments *arguments, DWORD from, DWORD until, rule_work work, void *context)
{
	IUnknown *unknown;
	IEnumVARIANT *all;
	VARIANT one;
	DWORD found = 0;
	check(INetFwRules_get__NewEnum(rules, &unknown));
	check(IUnknown_QueryInterface(unknown, &IID_IEnumVARIANT, (void **)&all));
	VariantInit(&one);
	while (IEnumVARIANT_Next(all, 1, &one, NULL) == S_OK) {
		INetFwRule *rule;
		if (SUCCEEDED(IDispatch_QueryInterface(one.pdispVal, &IID_INetFwRule, (void **)&rule))) {
			if (answers(rule, arguments, from, until)) {
				++found;
				work(rule, context);
			}
			INetFwRule_Release(rule);
		}
		VariantClear(&one);
	}
	return found;
}

static void delete_rule(INetFwRule *rule, void *context)
{
	BSTR name;
	check(INetFwRule_get_Name(rule, &name));
	check(INetFwRules_Remove(rules, name));
}

struct setting {
	const struct Arguments *arguments;
	DWORD from;
};

static void set_rule(INetFwRule *rule, void *context)
{
	const struct setting *const what = context;
	const WCHAR *const name = value_of(what->arguments, what->from, L"NAME");
	if (name)
		check(INetFwRule_put_Name(rule, SysAllocString(name)));
	fill(rule, what->arguments, what->from);
}

static void put_line(struct Text *text, const WCHAR *label, const WCHAR *value)
{
	put_field(text, label, 38, TRUE);
	text_put(text, value ? value : L"");
	text_put(text, L"\r\n");
}

static void show_rule(INetFwRule *rule, void *context)
{
	struct Text text = {0}, part = {0};
	BSTR name = NULL, program = NULL, ports = NULL, remote_ports = NULL, addresses = NULL, remote = NULL, group = NULL;
	VARIANT_BOOL enabled = VARIANT_FALSE, edge = VARIANT_FALSE;
	NET_FW_RULE_DIRECTION direction = NET_FW_RULE_DIR_IN;
	NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
	LONG protocol = NET_FW_IP_PROTOCOL_ANY, profiles = 0;
	INetFwRule_get_Name(rule, &name);
	INetFwRule_get_ApplicationName(rule, &program);
	INetFwRule_get_LocalPorts(rule, &ports);
	INetFwRule_get_RemotePorts(rule, &remote_ports);
	INetFwRule_get_LocalAddresses(rule, &addresses);
	INetFwRule_get_RemoteAddresses(rule, &remote);
	INetFwRule_get_Grouping(rule, &group);
	INetFwRule_get_Enabled(rule, &enabled);
	INetFwRule_get_EdgeTraversal(rule, &edge);
	INetFwRule_get_Direction(rule, &direction);
	INetFwRule_get_Action(rule, &action);
	INetFwRule_get_Protocol(rule, &protocol);
	INetFwRule_get_Profiles(rule, &profiles);
	text_put(&text, L"\r\n");
	put_line(&text, L"Rule Name:", name);
	text_put(&text, L"----------------------------------------------------------------------\r\n");
	put_line(&text, L"Enabled:", enabled ? L"Yes" : L"No");
	put_line(&text, L"Direction:", direction == NET_FW_RULE_DIR_IN ? L"In" : L"Out");
	if (profiles & NET_FW_PROFILE2_DOMAIN)
		text_put(&part, L"Domain");
	if (profiles & NET_FW_PROFILE2_PRIVATE)
		text_put(&part, part.size ? L",Private" : L"Private");
	if (profiles & NET_FW_PROFILE2_PUBLIC)
		text_put(&part, part.size ? L",Public" : L"Public");
	put_line(&text, L"Profiles:", part.data);
	put_line(&text, L"Grouping:", group);
	put_line(&text, L"LocalIP:", !addresses || equal(addresses, L"*") ? L"Any" : addresses);
	put_line(&text, L"RemoteIP:", !remote || equal(remote, L"*") ? L"Any" : remote);
	part.size = 0;
	put_number(&part, (ULONGLONG)protocol, FALSE);
	put_line(&text, L"Protocol:", protocol == NET_FW_IP_PROTOCOL_TCP ? L"TCP" : protocol == NET_FW_IP_PROTOCOL_UDP ? L"UDP" : protocol == 1 ? L"ICMPv4" : protocol == 58 ? L"ICMPv6" :
		protocol == NET_FW_IP_PROTOCOL_ANY ? L"Any" : part.data);
	if (protocol == NET_FW_IP_PROTOCOL_TCP || protocol == NET_FW_IP_PROTOCOL_UDP) {
		put_line(&text, L"LocalPort:", !ports || equal(ports, L"*") ? L"Any" : ports);
		put_line(&text, L"RemotePort:", !remote_ports || equal(remote_ports, L"*") ? L"Any" : remote_ports);
	}
	put_line(&text, L"Edge traversal:", edge ? L"Yes" : L"No");
	if (context)
		put_line(&text, L"Program:", program);
	put_line(&text, L"Action:", action == NET_FW_ACTION_ALLOW ? L"Allow" : L"Block");
	say_text(&text);
}

/* ---- ADVFIREWALL ---- */

static void add_rule(const struct Arguments *arguments, DWORD from)
{
	const WCHAR *const name = value_of(arguments, from, L"NAME");
	INetFwRule *rule;
	if (!name || !*name || !value_of(arguments, from, L"DIR") || !value_of(arguments, from, L"ACTION"))
		leave(L"\r\nOne or more essential parameters were not entered.\r\nVerify the required parameters, and reenter them.\r\n", 1);
	check(CoCreateInstance(&CLSID_NetFwRule, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwRule, (void **)&rule));
	check(INetFwRule_put_Name(rule, SysAllocString(name)));
	check(INetFwRule_put_Enabled(rule, VARIANT_TRUE));
	fill(rule, arguments, from);
	check(INetFwRules_Add(rules, rule));
	leave(L"Ok.\r\n", 0);
}

static void work_on_rules(const struct Arguments *arguments, const WCHAR *verb, DWORD from)
{
	DWORD found, until = arguments->count;
	struct setting what = {arguments, 0};
	struct Text text = {0};
	if (!equal(verb, L"SET") && !value_of(arguments, from, L"NAME"))
		leave(L"\r\nOne or more essential parameters were not entered.\r\nVerify the required parameters, and reenter them.\r\n", 1);
	if (equal(verb, L"SHOW")) {
		const BOOL verbose = equal(arguments->items[arguments->count - 1], L"VERBOSE");
		found = each_rule(arguments, from, until, show_rule, verbose ? &what : NULL);
	} else if (equal(verb, L"DELETE")) {
		found = each_rule(arguments, from, until, delete_rule, NULL);
	} else {
		/* SET RULE names the rules, then after NEW what they are to be. */
		for (until = from; until < arguments->count && !equal(arguments->items[until], L"NEW"); ++until)
			;
		if (until == arguments->count)
			refuse();
		what.from = until + 1;
		const struct Arguments first = {arguments->items, until};
		const WCHAR *const group = value_of(&first, from, L"GROUP"), *const enable = value_of(arguments, what.from, L"ENABLE");
		if (group && enable) {
			const HRESULT status = INetFwPolicy2_EnableRuleGroup(policy, NET_FW_PROFILE2_ALL, SysAllocString(group), yes(enable));
			found = status != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
			if (found)
				check(status);
		} else {
			found = each_rule(arguments, from, until, set_rule, &what);
		}
	}
	if (!found)
		leave(L"\r\nNo rules match the specified criteria.\r\n", 1);
	if (!equal(verb, L"SHOW")) {
		text_put(&text, equal(verb, L"SET") ? L"\r\nUpdated " : L"\r\nDeleted ");
		put_number(&text, found, FALSE);
		text_put(&text, L" rule(s).\r\n");
		say_text(&text);
	}
	leave(L"Ok.\r\n", 0);
}

static LONG named_profiles(const WCHAR *name)
{
	LONG current = NET_FW_PROFILE2_PRIVATE;
	INetFwPolicy2_get_CurrentProfileTypes(policy, &current);
	return equal(name, L"ALLPROFILES") ? 7 : equal(name, L"CURRENTPROFILE") ? current : equal(name, L"DOMAINPROFILE") ? NET_FW_PROFILE2_DOMAIN :
		equal(name, L"PRIVATEPROFILE") ? NET_FW_PROFILE2_PRIVATE : equal(name, L"PUBLICPROFILE") ? NET_FW_PROFILE2_PUBLIC : 0;
}

static void set_profile(const struct Arguments *arguments, LONG profiles)
{
	const WCHAR *const what = arguments->count > 3 ? arguments->items[3] : L"", *const value = arguments->count > 4 ? arguments->items[4] : L"",
		*const second = arguments->count > 5 ? arguments->items[5] : L"";
	for (LONG each = NET_FW_PROFILE2_DOMAIN; each <= NET_FW_PROFILE2_PUBLIC; each <<= 1) {
		if (!(profiles & each))
			continue;
		if (equal(what, L"STATE")) {
			check(INetFwPolicy2_put_FirewallEnabled(policy, each, equal(value, L"NOTCONFIGURED") ? VARIANT_TRUE : yes(value)));
		} else if (equal(what, L"FIREWALLPOLICY")) {
			if (!starts(value, L"BLOCKINBOUND") && !starts(value, L"ALLOWINBOUND"))
				refuse();
			DWORD comma = 0;
			while (value[comma] && value[comma] != L',')
				++comma;
			const WCHAR *const out = value[comma] ? value + comma + 1 : L"ALLOWOUTBOUND";
			check(INetFwPolicy2_put_DefaultInboundAction(policy, each, starts(value, L"BLOCK") ? NET_FW_ACTION_BLOCK : NET_FW_ACTION_ALLOW));
			check(INetFwPolicy2_put_BlockAllInboundTraffic(policy, each, starts(value, L"BLOCKINBOUNDALWAYS") ? VARIANT_TRUE : VARIANT_FALSE));
			check(INetFwPolicy2_put_DefaultOutboundAction(policy, each, equal(out, L"BLOCKOUTBOUND") ? NET_FW_ACTION_BLOCK : NET_FW_ACTION_ALLOW));
		} else if (equal(what, L"SETTINGS") && equal(value, L"INBOUNDUSERNOTIFICATION")) {
			check(INetFwPolicy2_put_NotificationsDisabled(policy, each, yes(second) ? VARIANT_FALSE : VARIANT_TRUE));
		} else {
			refuse();
		}
	}
	leave(L"Ok.\r\n", 0);
}

static void show_profiles(LONG profiles)
{
	static const WCHAR *const names[] = {L"Domain", L"Private", NULL, L"Public"};
	struct Text text = {0};
	for (LONG each = NET_FW_PROFILE2_DOMAIN; each <= NET_FW_PROFILE2_PUBLIC; each <<= 1) {
		VARIANT_BOOL enabled = VARIANT_FALSE, silent = VARIANT_FALSE;
		NET_FW_ACTION in = NET_FW_ACTION_BLOCK, out = NET_FW_ACTION_ALLOW;
		if (!(profiles & each))
			continue;
		INetFwPolicy2_get_FirewallEnabled(policy, each, &enabled);
		INetFwPolicy2_get_NotificationsDisabled(policy, each, &silent);
		INetFwPolicy2_get_DefaultInboundAction(policy, each, &in);
		INetFwPolicy2_get_DefaultOutboundAction(policy, each, &out);
		text_put(&text, L"\r\n");
		text_put(&text, names[each - 1]);
		text_put(&text, L" Profile Settings: \r\n----------------------------------------------------------------------\r\n");
		put_line(&text, L"State", enabled ? L"ON" : L"OFF");
		text_put(&text, L"Firewall Policy                       ");
		text_put(&text, in == NET_FW_ACTION_BLOCK ? L"BlockInbound" : L"AllowInbound");
		text_put(&text, out == NET_FW_ACTION_BLOCK ? L",BlockOutbound\r\n" : L",AllowOutbound\r\n");
		put_line(&text, L"InboundUserNotification", silent ? L"Disable" : L"Enable");
	}
	say_text(&text);
	leave(L"Ok.\r\n", 0);
}

static void advanced(const struct Arguments *arguments)
{
	const WCHAR *const first = arguments->count > 1 ? arguments->items[1] : L"", *const second = arguments->count > 2 ? arguments->items[2] : L"",
		*const third = arguments->count > 3 ? arguments->items[3] : L"";
	open_policy();
	if (equal(first, L"FIREWALL") && equal(third, L"RULE")) {
		if (equal(second, L"ADD"))
			add_rule(arguments, 4);
		if (equal(second, L"SET") || equal(second, L"DELETE") || equal(second, L"SHOW"))
			work_on_rules(arguments, second, 4);
	}
	if (equal(first, L"RESET")) {
		check(INetFwPolicy2_RestoreLocalFirewallDefaults(policy));
		leave(L"Ok.\r\n", 0);
	}
	if (equal(first, L"SET") && named_profiles(second))
		set_profile(arguments, named_profiles(second));
	if (equal(first, L"SHOW") && named_profiles(second))
		show_profiles(named_profiles(second));
	leave(L"The following command was not found.", 1);
}

/* ---- the older FIREWALL context ---- */

/* A value by its name or, where none is named, by its place. */
static const WCHAR *older_value(const struct Arguments *arguments, const WCHAR *name, DWORD place)
{
	const WCHAR *const named = value_of(arguments, 3, name);
	if (named)
		return named;
	if (3 + place >= arguments->count)
		return NULL;
	for (DWORD index = 0; arguments->items[3 + place][index]; ++index)
		if (arguments->items[3 + place][index] == L'=')
			return NULL;
	return arguments->items[3 + place];
}

static void older(const struct Arguments *arguments)
{
	const WCHAR *const verb = arguments->count > 1 ? arguments->items[1] : L"", *const what = arguments->count > 2 ? arguments->items[2] : L"";
	INetFwMgr *manager;
	INetFwPolicy *local;
	INetFwProfile *profile;
	HRESULT status = E_INVALIDARG;
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	check(CoCreateInstance(&CLSID_NetFwMgr, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwMgr, (void **)&manager));
	check(INetFwMgr_get_LocalPolicy(manager, &local));
	check(INetFwPolicy_get_CurrentProfile(local, &profile));
	if (equal(what, L"ALLOWEDPROGRAM")) {
		const WCHAR *const program = older_value(arguments, L"PROGRAM", 0), *const name = older_value(arguments, L"NAME", 1), *const mode = older_value(arguments, L"MODE", 2);
		INetFwAuthorizedApplications *all;
		check(INetFwProfile_get_AuthorizedApplications(profile, &all));
		if (!program)
			refuse();
		if (equal(verb, L"DELETE")) {
			status = INetFwAuthorizedApplications_Remove(all, SysAllocString(program));
		} else if (equal(verb, L"ADD") || equal(verb, L"SET")) {
			INetFwAuthorizedApplication *one;
			check(CoCreateInstance(&CLSID_NetFwAuthorizedApplication, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwAuthorizedApplication, (void **)&one));
			check(INetFwAuthorizedApplication_put_ProcessImageFileName(one, SysAllocString(program)));
			check(INetFwAuthorizedApplication_put_Name(one, SysAllocString(name ? name : program)));
			if (mode)
				check(INetFwAuthorizedApplication_put_Enabled(one, yes(mode)));
			status = INetFwAuthorizedApplications_Add(all, one);
		}
	} else if (equal(what, L"PORTOPENING")) {
		const WCHAR *const protocol = older_value(arguments, L"PROTOCOL", 0), *const port = older_value(arguments, L"PORT", 1), *const name = older_value(arguments, L"NAME", 2),
			*const mode = older_value(arguments, L"MODE", 3);
		INetFwOpenPorts *all;
		ULONGLONG number;
		check(INetFwProfile_get_GloballyOpenPorts(profile, &all));
		if (!protocol || !port || !read_number(port, &number) || !number || number > 65535)
			refuse();
		for (int each = 0; each < 2; ++each) {
			const NET_FW_IP_PROTOCOL one = each ? NET_FW_IP_PROTOCOL_UDP : NET_FW_IP_PROTOCOL_TCP;
			if (!equal(protocol, L"ALL") && !equal(protocol, each ? L"UDP" : L"TCP"))
				continue;
			if (equal(verb, L"DELETE")) {
				status = INetFwOpenPorts_Remove(all, (LONG)number, one);
			} else if (equal(verb, L"ADD") || equal(verb, L"SET")) {
				INetFwOpenPort *made;
				check(CoCreateInstance(&CLSID_NetFwOpenPort, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwOpenPort, (void **)&made));
				check(INetFwOpenPort_put_Protocol(made, one));
				check(INetFwOpenPort_put_Port(made, (LONG)number));
				check(INetFwOpenPort_put_Name(made, SysAllocString(name ? name : port)));
				if (mode)
					check(INetFwOpenPort_put_Enabled(made, yes(mode)));
				status = INetFwOpenPorts_Add(all, made);
			}
			check(status);
		}
	} else if (equal(what, L"OPMODE")) {
		const WCHAR *const mode = older_value(arguments, L"MODE", 0);
		if (equal(verb, L"SET") && mode)
			status = INetFwProfile_put_FirewallEnabled(profile, yes(mode));
		if (equal(verb, L"SHOW")) {
			VARIANT_BOOL enabled = VARIANT_FALSE;
			INetFwProfile_get_FirewallEnabled(profile, &enabled);
			say(enabled ? L"\r\nStandard profile configuration (current):\r\n" L"Operational mode                  = Enable\r\n" :
				L"\r\nStandard profile configuration (current):\r\n" L"Operational mode                  = Disable\r\n");
			status = S_OK;
		}
	} else {
		leave(L"The following command was not found.", 1);
	}
	check(status);
	leave(L"Ok.\r\n", 0);
}

/* ---- HTTP ---- */

static void said(ULONG error)
{
	struct Text text = {0};
	WCHAR *message = NULL;
	if (!error)
		return;
	FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, (WCHAR *)&message, 0, NULL);
	text_put(&text, L"\r\nUrl reservation failed, Error: ");
	put_number(&text, error, FALSE);
	text_put(&text, L"\r\n");
	text_put(&text, message);
	say_text(&text);
	ExitProcess(1);
}

/* What a user may do with an address, as a security descriptor: to listen is GX, to hand rights on is GW. */
static WCHAR *rights_of(const WCHAR *user, BOOL listens, BOOL delegates)
{
	struct Text text = {0};
	DWORD size = 0, domain_size = 0;
	SID_NAME_USE kind;
	WCHAR *name = NULL;
	LookupAccountNameW(NULL, user, NULL, &size, NULL, &domain_size, &kind);
	PSID const sid = allocate(size);
	WCHAR *const domain = allocate((domain_size + 1) * sizeof(WCHAR));
	if (!size || !LookupAccountNameW(NULL, user, sid, &size, domain, &domain_size, &kind) || !ConvertSidToStringSidW(sid, &name))
		said(GetLastError());
	text_put(&text, L"D:(A;;");
	text_put(&text, listens ? L"GX" : L"");
	text_put(&text, delegates ? L"GW" : L"");
	text_put(&text, L";;;");
	text_put(&text, name);
	text_put(&text, L")");
	return text_take(&text);
}

static void show_reservations(const WCHAR *url)
{
	HTTP_SERVICE_CONFIG_URLACL_QUERY query = {url ? HttpServiceConfigQueryExact : HttpServiceConfigQueryNext, {(WCHAR *)url}, 0};
	struct Text text = {0};
	DWORD found = 0;
	text_put(&text, L"\r\nURL Reservations: \r\n----------------- \r\n");
	for (;; ++query.dwToken) {
		ULONG size = 0;
		ULONG error = HttpQueryServiceConfiguration(NULL, HttpServiceConfigUrlAclInfo, &query, sizeof query, NULL, 0, &size, NULL);
		if (error != ERROR_INSUFFICIENT_BUFFER)
			break;
		HTTP_SERVICE_CONFIG_URLACL_SET *const one = allocate(size);
		if (HttpQueryServiceConfiguration(NULL, HttpServiceConfigUrlAclInfo, &query, sizeof query, one, size, &size, NULL))
			break;
		++found;
		text_put(&text, L"\r\n    Reserved URL            : ");
		text_put(&text, one->KeyDesc.pUrlPrefix);
		text_put(&text, L" \r\n            SDDL: ");
		text_put(&text, one->ParamDesc.pStringSecurityDescriptor);
		text_put(&text, L" \r\n");
		release(one);
		if (url)
			break;
	}
	if (url && !found)
		leave(L"\r\nThe system cannot find the file specified.\r\n", 1);
	say_text(&text);
	leave(L"", 0);
}

static void server(const struct Arguments *arguments)
{
	const WCHAR *const verb = arguments->count > 1 ? arguments->items[1] : L"";
	const BOOL settled = arguments->count > 2 && equal(arguments->items[2], L"URLACL");
	const HTTPAPI_VERSION version = HTTPAPI_VERSION_1;
	HTTP_SERVICE_CONFIG_URLACL_SET what = {{(WCHAR *)value_of(arguments, 3, L"URL")}, {NULL}};
	if (!settled)
		leave(L"The following command was not found.", 1);
	/* The address may also be given alone. */
	if (!what.KeyDesc.pUrlPrefix && arguments->count > 3 && starts(arguments->items[3], L"HTTP"))
		what.KeyDesc.pUrlPrefix = arguments->items[3];
	said(HttpInitialize(version, HTTP_INITIALIZE_CONFIG, NULL));
	if (equal(verb, L"SHOW"))
		show_reservations(what.KeyDesc.pUrlPrefix);
	if (!what.KeyDesc.pUrlPrefix)
		leave(L"\r\nOne or more essential parameters were not entered.\r\nVerify the required parameters, and reenter them.\r\n", 1);
	if (equal(verb, L"DELETE")) {
		said(HttpDeleteServiceConfiguration(NULL, HttpServiceConfigUrlAclInfo, &what, sizeof what, NULL));
		leave(L"\r\nURL reservation successfully deleted\r\n", 0);
	}
	if (equal(verb, L"ADD")) {
		const WCHAR *const user = value_of(arguments, 3, L"USER"), *const listen = value_of(arguments, 3, L"LISTEN"), *const delegate = value_of(arguments, 3, L"DELEGATE"),
			*const given = value_of(arguments, 3, L"SDDL");
		if (!user && !given)
			leave(L"\r\nOne or more essential parameters were not entered.\r\nVerify the required parameters, and reenter them.\r\n", 1);
		what.ParamDesc.pStringSecurityDescriptor = given ? (WCHAR *)given : rights_of(user, !listen || yes(listen), delegate && yes(delegate));
		said(HttpSetServiceConfiguration(NULL, HttpServiceConfigUrlAclInfo, &what, sizeof what, NULL));
		leave(L"\r\nURL reservation successfully added\r\n", 0);
	}
	leave(L"The following command was not found.", 1);
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	start_tool();
	read_arguments(&arguments);
	/* "-c context" and "-r computer" may come first. */
	while (arguments.count > 1 && (switch_is(arguments.items[0], L"/C") || switch_is(arguments.items[0], L"/R"))) {
		const BOOL context = switch_is(arguments.items[0], L"/C");
		arguments.items += context ? 1 : 2;
		arguments.count -= context ? 1 : 2;
	}
	if (!arguments.count || switch_is(arguments.items[0], L"/?") || equal(arguments.items[0], L"HELP") || equal(arguments.items[0], L"?"))
		leave(L"\r\nUsage: netsh [-c Context] [-r RemoteMachine] [Command]\r\n\r\nadvfirewall    - Changes to the `netsh advfirewall' context.\r\n"
			L"firewall       - Changes to the `netsh firewall' context.\r\nhttp           - Changes to the `netsh http' context.\r\nwinsock        - Changes to the `netsh winsock' context.", 0);
	if (equal(arguments.items[0], L"ADVFIREWALL"))
		advanced(&arguments);
	if (equal(arguments.items[0], L"FIREWALL"))
		older(&arguments);
	if (equal(arguments.items[0], L"HTTP"))
		server(&arguments);
	/* The catalogue of providers is what Raven makes it at every start. */
	if (equal(arguments.items[0], L"WINSOCK") && arguments.count > 1 && equal(arguments.items[1], L"RESET"))
		leave(L"\r\nSuccessfully reset the Winsock Catalog.\r\nYou must restart the computer in order to complete the reset.\r\n", 0);
	leave(L"The following command was not found.", 1);
	return 0;
}
