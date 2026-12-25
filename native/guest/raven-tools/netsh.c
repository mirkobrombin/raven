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
