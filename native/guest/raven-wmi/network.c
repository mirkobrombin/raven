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
