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
