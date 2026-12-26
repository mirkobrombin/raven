/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: the network's adapters, their settings and routes, and the class that answers whether a machine does. */
#include "wmi.h"
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>

static const class_property adapter[] = {
	{L"AdapterType", CIM_STRING}, {L"AdapterTypeID", CIM_UINT16}, {L"Availability", CIM_UINT16}, {L"Caption", CIM_STRING}, {L"Description", CIM_STRING},
	{L"DeviceID", CIM_STRING, TRUE}, {L"GUID", CIM_STRING}, {L"Index", CIM_UINT32}, {L"Installed", CIM_BOOLEAN}, {L"InterfaceIndex", CIM_UINT32},
	{L"MACAddress", CIM_STRING}, {L"Manufacturer", CIM_STRING}, {L"Name", CIM_STRING}, {L"NetConnectionID", CIM_STRING}, {L"NetConnectionStatus", CIM_UINT16},
	{L"NetEnabled", CIM_BOOLEAN}, {L"PhysicalAdapter", CIM_BOOLEAN}, {L"PNPDeviceID", CIM_STRING}, {L"ProductName", CIM_STRING}, {L"ServiceName", CIM_STRING},
	{L"Speed", CIM_UINT64}, {L"Status", CIM_STRING},
};
static const class_property settings[] = {
	{L"Caption", CIM_STRING}, {L"DefaultIPGateway", CIM_STRING | CIM_FLAG_ARRAY}, {L"Description", CIM_STRING}, {L"DHCPEnabled", CIM_BOOLEAN}, {L"DHCPServer", CIM_STRING},
	{L"DNSDomain", CIM_STRING}, {L"DNSHostName", CIM_STRING}, {L"DNSServerSearchOrder", CIM_STRING | CIM_FLAG_ARRAY}, {L"Index", CIM_UINT32, TRUE},
	{L"InterfaceIndex", CIM_UINT32}, {L"IPAddress", CIM_STRING | CIM_FLAG_ARRAY}, {L"IPConnectionMetric", CIM_UINT32}, {L"IPEnabled", CIM_BOOLEAN},
	{L"IPSubnet", CIM_STRING | CIM_FLAG_ARRAY}, {L"MACAddress", CIM_STRING}, {L"MTU", CIM_UINT32}, {L"ServiceName", CIM_STRING}, {L"SettingID", CIM_STRING},
};
static const class_property route[] = {
	{L"Destination", CIM_STRING, TRUE}, {L"InterfaceIndex", CIM_SINT32, TRUE}, {L"Mask", CIM_STRING, TRUE}, {L"Metric1", CIM_SINT32}, {L"NextHop", CIM_STRING, TRUE},
	{L"Protocol", CIM_UINT32}, {L"Type", CIM_UINT32},
};
static const class_property ping[] = {
	{L"Address", CIM_STRING, TRUE}, {L"BufferSize", CIM_UINT32}, {L"ProtocolAddress", CIM_STRING}, {L"ResponseTime", CIM_UINT32}, {L"ResponseTimeToLive", CIM_UINT32},
	{L"StatusCode", CIM_UINT32}, {L"Timeout", CIM_UINT32}, {L"TimeToLive", CIM_UINT32},
};

static IP_ADAPTER_ADDRESSES *list_adapters(void)
{
	ULONG size = 0;
	const ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST;
	GetAdaptersAddresses(AF_UNSPEC, flags, NULL, NULL, &size);
	IP_ADAPTER_ADDRESSES *all = size ? wmi_alloc(size) : NULL;
	if (all && GetAdaptersAddresses(AF_UNSPEC, flags, NULL, all, &size) != ERROR_SUCCESS) {
		wmi_free(all);
		all = NULL;
	}
	return all;
}

static void put_hardware_address(class_object *object, const IP_ADAPTER_ADDRESSES *one)
{
	WCHAR text[24];
	const BYTE *bytes = one->PhysicalAddress;
	if (one->PhysicalAddressLength != 6)
		return;
	wsprintfW(text, L"%02X:%02X:%02X:%02X:%02X:%02X", bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5]);
	put_text(object, L"MACAddress", text);
}

static void put_identifier(class_object *object, const WCHAR *name, const IP_ADAPTER_ADDRESSES *one)
{
	WCHAR *text = one->AdapterName ? wmi_alloc((lstrlenA(one->AdapterName) + 1) * sizeof(*text)) : NULL;
	if (text) {
		MultiByteToWideChar(CP_ACP, 0, one->AdapterName, -1, text, lstrlenA(one->AdapterName) + 1);
		put_text(object, name, text);
	}
	wmi_free(text);
}

static void put_title(class_object *object, ULONG index, const IP_ADAPTER_ADDRESSES *one)
{
	WCHAR title[280];
	wsprintfW(title, L"[%08u] %.240s", index, one->Description);
	put_text(object, L"Caption", title);
	put_text(object, L"Description", one->Description);
	put_number(object, L"Index", index);
	put_number(object, L"InterfaceIndex", one->IfIndex);
}

static void fill_adapters(const class_schema *schema, instance_list *list)
{
	IP_ADAPTER_ADDRESSES *const all = list_adapters();
	ULONG index = 0;
	for (const IP_ADAPTER_ADDRESSES *one = all; one; one = one->Next) {
		const BOOL up = one->OperStatus == IfOperStatusUp, air = one->IfType == IF_TYPE_IEEE80211;
		WCHAR text[64];
		if (one->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
			continue;
		class_object *object = make_object(schema, TRUE);
		if (!object)
			break;
		put_title(object, ++index, one);
		wsprintfW(text, L"%u", index);
		put_text(object, L"DeviceID", text);
		put_text(object, L"Name", one->Description);
		put_text(object, L"ProductName", one->Description);
		put_text(object, L"NetConnectionID", one->FriendlyName);
		put_text(object, L"Manufacturer", L"Raven");
		put_text(object, L"ServiceName", air ? L"netwlan" : L"e1dexpress");
		put_text(object, L"AdapterType", one->IfType == IF_TYPE_ETHERNET_CSMACD || air ? L"Ethernet 802.3" : L"Wide Area Network (WAN)");
		put_number(object, L"AdapterTypeID", one->IfType == IF_TYPE_ETHERNET_CSMACD || air ? 0 : 3);
		put_hardware_address(object, one);
		put_identifier(object, L"GUID", one);
		wsprintfW(text, L"PCI\\VEN_1AF4&DEV_1000\\%u&0", index);
		put_text(object, L"PNPDeviceID", text);
		put_number(object, L"PhysicalAdapter", one->IfType == IF_TYPE_ETHERNET_CSMACD || air);
		put_number(object, L"Installed", 1);
		put_number(object, L"Availability", 3);
		put_number(object, L"NetEnabled", up);
		put_number(object, L"NetConnectionStatus", up ? 2 : 7);
		if (up)
			put_number(object, L"Speed", one->TransmitLinkSpeed);
		add_instance(list, object);
	}
	wmi_free(all);
}

/* The texts of a list of addresses, one after another in rows of the same size. */
typedef struct address_texts {
	WCHAR text[16][INET6_ADDRSTRLEN];
	const WCHAR *list[16];
	ULONG count;
} address_texts;

static void add_address(address_texts *texts, const SOCKET_ADDRESS *address)
{
	const SOCKADDR *name = address->lpSockaddr;
	const void *bytes = name->sa_family == AF_INET ? (const void *)&((const SOCKADDR_IN *)name)->sin_addr : (const void *)&((const SOCKADDR_IN6 *)name)->sin6_addr;
	if (texts->count < ARRAYSIZE(texts->list) && InetNtopW(name->sa_family, bytes, texts->text[texts->count], INET6_ADDRSTRLEN)) {
		texts->list[texts->count] = texts->text[texts->count];
		texts->count++;
	}
}

static void put_addresses(class_object *object, const WCHAR *name, const address_texts *texts)
{
	if (texts->count)
		put_texts(object, name, texts->list, texts->count);
}

/* The mask of an address of four bytes, and the length of the prefix of a longer one. */
static void add_mask(address_texts *texts, const IP_ADAPTER_UNICAST_ADDRESS *address)
{
	const ULONG length = address->OnLinkPrefixLength;
	const ULONG mask = length >= 32 ? 0xffffffff : length ? ~(0xffffffffu >> length) : 0;
	WCHAR *text = texts->text[texts->count];
	if (texts->count >= ARRAYSIZE(texts->list))
		return;
	if (address->Address.lpSockaddr->sa_family == AF_INET)
		wsprintfW(text, L"%u.%u.%u.%u", mask >> 24, mask >> 16 & 0xff, mask >> 8 & 0xff, mask & 0xff);
	else
		wsprintfW(text, L"%u", length);
	texts->list[texts->count++] = text;
}

static void put_settings(class_object *object, const IP_ADAPTER_ADDRESSES *one)
{
	address_texts *texts = wmi_alloc(4 * sizeof(*texts));
	address_texts *addresses = texts, *masks = texts + 1, *gateways = texts + 2, *servers = texts + 3;
	if (!texts)
		return;
	/* The addresses of four bytes come before the longer ones. */
	for (int family = AF_INET; family; family = family == AF_INET ? AF_INET6 : 0)
		for (const IP_ADAPTER_UNICAST_ADDRESS *at = one->FirstUnicastAddress; at; at = at->Next)
			if (at->Address.lpSockaddr->sa_family == family && addresses->count == masks->count) {
				add_address(addresses, &at->Address);
				if (addresses->count > masks->count)
					add_mask(masks, at);
			}
	for (const IP_ADAPTER_GATEWAY_ADDRESS_LH *at = one->FirstGatewayAddress; at; at = at->Next)
		add_address(gateways, &at->Address);
	for (const IP_ADAPTER_DNS_SERVER_ADDRESS *at = one->FirstDnsServerAddress; at; at = at->Next)
		add_address(servers, &at->Address);
	put_addresses(object, L"IPAddress", addresses);
	put_addresses(object, L"IPSubnet", masks);
	put_addresses(object, L"DefaultIPGateway", gateways);
	put_addresses(object, L"DNSServerSearchOrder", servers);
	put_number(object, L"IPEnabled", addresses->count != 0);
	wmi_free(texts);
}

static void fill_settings(const class_schema *schema, instance_list *list)
{
	IP_ADAPTER_ADDRESSES *const all = list_adapters();
	WCHAR computer[256];
	DWORD size = ARRAYSIZE(computer);
	ULONG index = 0;
	if (!GetComputerNameExW(ComputerNameDnsHostname, computer, &size))
		computer_name(computer, ARRAYSIZE(computer));
	for (const IP_ADAPTER_ADDRESSES *one = all; one; one = one->Next) {
		if (one->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
			continue;
		class_object *object = make_object(schema, TRUE);
		if (!object)
			break;
		put_title(object, ++index, one);
		put_identifier(object, L"SettingID", one);
		put_hardware_address(object, one);
		put_text(object, L"DNSHostName", computer);
		put_text(object, L"DNSDomain", one->DnsSuffix);
		put_text(object, L"ServiceName", one->IfType == IF_TYPE_IEEE80211 ? L"netwlan" : L"e1dexpress");
		put_number(object, L"DHCPEnabled", (one->Flags & IP_ADAPTER_DHCP_ENABLED) != 0);
		put_number(object, L"IPConnectionMetric", one->Ipv4Metric);
		put_number(object, L"MTU", one->Mtu);
		put_settings(object, one);
		add_instance(list, object);
	}
	wmi_free(all);
}

static void put_address(class_object *object, const WCHAR *name, DWORD address)
{
	WCHAR text[INET_ADDRSTRLEN];
	if (InetNtopW(AF_INET, &address, text, ARRAYSIZE(text)))
		put_text(object, name, text);
}

static void fill_routes(const class_schema *schema, instance_list *list)
{
	ULONG size = 0;
	GetIpForwardTable(NULL, &size, TRUE);
	MIB_IPFORWARDTABLE *table = size ? wmi_alloc(size) : NULL;
	if (table && GetIpForwardTable(table, &size, TRUE) == NO_ERROR)
		for (DWORD i = 0; i < table->dwNumEntries; i++) {
			const MIB_IPFORWARDROW *row = &table->table[i];
			class_object *object = make_object(schema, TRUE);
			if (!object)
				break;
			put_address(object, L"Destination", row->dwForwardDest);
			put_address(object, L"Mask", row->dwForwardMask);
			put_address(object, L"NextHop", row->dwForwardNextHop);
			put_number(object, L"InterfaceIndex", row->dwForwardIfIndex);
			put_number(object, L"Metric1", row->dwForwardMetric1);
			put_number(object, L"Type", row->dwForwardType);
			put_number(object, L"Protocol", row->dwForwardProto);
			add_instance(list, object);
		}
	wmi_free(table);
}

/* Asks the one machine a query names whether it answers. */
static void fill_ping(const class_schema *schema, instance_list *list)
{
	enum { TIMEOUT = 4000, PAYLOAD = 32 };
	ADDRINFOW hints = {.ai_family = AF_INET}, *found = NULL;
	BYTE sent[PAYLOAD] = {0}, answer[sizeof(ICMP_ECHO_REPLY) + PAYLOAD + 8];
	WSADATA started;
	class_object *object = list->wanted ? make_object(schema, TRUE) : NULL;
	if (!object)
		return;
	put_text(object, L"Address", list->wanted);
	put_number(object, L"BufferSize", PAYLOAD);
	put_number(object, L"Timeout", TIMEOUT);
	put_number(object, L"TimeToLive", 80);
	const int ready = WSAStartup(MAKEWORD(2, 2), &started);
	if (!ready && !GetAddrInfoW(list->wanted, NULL, &hints, &found) && found) {
		const DWORD address = ((SOCKADDR_IN *)found->ai_addr)->sin_addr.s_addr;
		const HANDLE port = IcmpCreateFile();
		const ICMP_ECHO_REPLY *reply = (const ICMP_ECHO_REPLY *)answer;
		put_address(object, L"ProtocolAddress", address);
		if (port != INVALID_HANDLE_VALUE) {
			if (IcmpSendEcho(port, address, sent, PAYLOAD, NULL, answer, sizeof answer, TIMEOUT)) {
				put_number(object, L"StatusCode", reply->Status);
				put_number(object, L"ResponseTime", reply->RoundTripTime);
				put_number(object, L"ResponseTimeToLive", reply->Options.Ttl);
			} else
				put_number(object, L"StatusCode", GetLastError());
			IcmpCloseHandle(port);
		}
	}
	if (found)
		FreeAddrInfoW(found);
	if (!ready)
		WSACleanup();
	add_instance(list, object);
}

static const class_schema schemas[] = {
	{L"Win32_NetworkAdapter", PROPERTIES(adapter), fill_adapters},
	{L"Win32_NetworkAdapterConfiguration", PROPERTIES(settings), fill_settings},
	{L"Win32_IP4RouteTable", PROPERTIES(route), fill_routes},
	{L"Win32_PingStatus", PROPERTIES(ping), fill_ping},
};
const schema_table network_classes = {PROPERTIES(schemas)};
