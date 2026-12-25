/* ipconfig.exe: IPCONFIG [/ALL | /RELEASE | /RENEW | /FLUSHDNS | /DISPLAYDNS] shows how this computer is on its networks. The host keeps the addresses,
   so asking for new ones shows those there are. */

#include <winsock2.h>
#include "tool.h"
#include <ws2tcpip.h>
#include <iphlpapi.h>

static void put_label(struct Text *text, const WCHAR *label)
{
	const DWORD size = length(label);
	text_put(text, L"   ");
	text_put(text, label);
	for (DWORD index = size; index < 34; ++index)
		text_char(text, (index - size) % 2 ? L'.' : L' ');
	text_put(text, L". : ");
}

static void put_row(struct Text *text, const WCHAR *label, const WCHAR *value)
{
	put_label(text, label);
	text_put(text, value);
	text_put(text, L"\r\n");
}

static void put_address(struct Text *text, const WCHAR *label, const SOCKET_ADDRESS *address)
{
	WCHAR shown[80];
	DWORD size = sizeof shown / sizeof shown[0];
	if (!WSAAddressToStringW(address->lpSockaddr, (DWORD)address->iSockaddrLength, NULL, shown, &size))
		put_row(text, label, shown);
}

static void put_mask(struct Text *text, BYTE prefix)
{
	const DWORD mask = prefix ? 0xffffffffu << (32 - prefix) : 0;
	struct Text made = {0};
	for (int part = 3; part >= 0; --part) {
		put_number(&made, mask >> (part * 8) & 255, FALSE);
		if (part)
			text_char(&made, L'.');
	}
	put_row(text, L"Subnet Mask", made.data);
	release(made.data);
}

static void put_adapter(struct Text *text, const IP_ADAPTER_ADDRESSES *adapter, BOOL all)
{
	const WCHAR *const kind = adapter->IfType == IF_TYPE_IEEE80211 ? L"Wireless LAN adapter " : adapter->IfType == IF_TYPE_TUNNEL ? L"Tunnel adapter " : L"Ethernet adapter ";
	const BOOL up = adapter->OperStatus == IfOperStatusUp;
	text_put(text, L"\r\n");
	text_put(text, kind);
	text_put(text, adapter->FriendlyName);
	text_put(text, L":\r\n\r\n");
	if (!up)
		put_row(text, L"Media State", L"Media disconnected");
	put_row(text, L"Connection-specific DNS Suffix", adapter->DnsSuffix ? adapter->DnsSuffix : L"");
	if (all) {
		struct Text bytes = {0};
		put_row(text, L"Description", adapter->Description);
		for (DWORD index = 0; index < adapter->PhysicalAddressLength; ++index) {
			if (index)
				text_char(&bytes, L'-');
			put_hex(&bytes, adapter->PhysicalAddress[index], 2, FALSE);
		}
		put_row(text, L"Physical Address", bytes.data ? bytes.data : L"");
		put_row(text, L"DHCP Enabled", adapter->Flags & IP_ADAPTER_DHCP_ENABLED ? L"Yes" : L"No");
		release(bytes.data);
	}
	for (const IP_ADAPTER_UNICAST_ADDRESS *one = adapter->FirstUnicastAddress; up && one; one = one->Next) {
		const BOOL old = one->Address.lpSockaddr->sa_family == AF_INET;
		put_address(text, old ? L"IPv4 Address" : L"IPv6 Address", &one->Address);
		if (old)
			put_mask(text, one->OnLinkPrefixLength);
	}
	if (up && !adapter->FirstGatewayAddress)
		put_row(text, L"Default Gateway", L"");
	for (const IP_ADAPTER_GATEWAY_ADDRESS_LH *one = adapter->FirstGatewayAddress; up && one; one = one->Next)
		put_address(text, one == adapter->FirstGatewayAddress ? L"Default Gateway" : L"", &one->Address);
	for (const IP_ADAPTER_DNS_SERVER_ADDRESS *one = adapter->FirstDnsServerAddress; all && up && one; one = one->Next)
		put_address(text, one == adapter->FirstDnsServerAddress ? L"DNS Servers" : L"", &one->Address);
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	WSADATA sockets;
	ULONG size = 0;
	struct Text text = {0};
	BOOL all = FALSE;
	start_tool();
	read_arguments(&arguments);
	text_put(&text, L"\r\nWindows IP Configuration\r\n\r\n");
	if (arguments.count) {
		const WCHAR *const asked = arguments.items[0];
		if (switch_is(asked, L"/FLUSHDNS")) {
			/* No import library has it for both widths. */
			const HMODULE resolver = LoadLibraryW(L"dnsapi.dll");
			BOOL (WINAPI *const flush)(void) = resolver ? (void *)GetProcAddress(resolver, "DnsFlushResolverCache") : NULL;
			const BOOL done = flush && flush();
			text_put(&text, done ? L"Successfully flushed the DNS Resolver Cache.\r\n" : L"Could not flush the DNS Resolver Cache.\r\n");
			say_text(&text);
			ExitProcess(!done);
		}
		if (switch_is(asked, L"/REGISTERDNS") || switch_is(asked, L"/DISPLAYDNS")) {
			say_text(&text);
			ExitProcess(0);
		}
		all = switch_is(asked, L"/ALL");
		if (!all && !switch_is(asked, L"/RENEW") && !switch_is(asked, L"/RELEASE") && !switch_is(asked, L"/RENEW6") && !switch_is(asked, L"/RELEASE6")) {
			say(switch_is(asked, L"/?") ? L"" : L"\r\nError: unrecognized or incomplete command line.\r\n");
			say(L"\r\nUSAGE:\r\n    ipconfig [/? | /all | /renew | /release | /flushdns | /displaydns | /registerdns]\r\n");
			ExitProcess(!switch_is(asked, L"/?"));
		}
	}
	WSAStartup(MAKEWORD(2, 2), &sockets);
	if (all) {
		WCHAR name[256] = L"";
		DWORD room = sizeof name / sizeof name[0];
		GetComputerNameExW(ComputerNameDnsHostname, name, &room);
		put_row(&text, L"Host Name", name);
		room = sizeof name / sizeof name[0];
		name[0] = 0;
		GetComputerNameExW(ComputerNameDnsDomain, name, &room);
		put_row(&text, L"Primary Dns Suffix", name);
	}
	GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS, NULL, NULL, &size);
	IP_ADAPTER_ADDRESSES *const first = allocate(size + 4096);
	size += 4096;
	const ULONG status = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS, NULL, first, &size);
	if (status && status != ERROR_NO_DATA) {
		complain(L"An internal error occurred: the adapters could not be read.\r\n");
		ExitProcess(1);
	}
	for (const IP_ADAPTER_ADDRESSES *one = status ? NULL : first; one; one = one->Next)
		if (one->IfType != IF_TYPE_SOFTWARE_LOOPBACK)
			put_adapter(&text, one, all);
	say_text(&text);
	ExitProcess(0);
	return 0;
}
