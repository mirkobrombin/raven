/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* dhcpcsvc.dll: what the DHCP server told of the network. The host keeps the lease; what of it reached the network's settings is
 * answered from there, and any other option is one the server did not send. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <dhcpcsdk.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

typedef struct {
	BYTE *at, *end;
	DWORD needed;
} room;

static void put(room *out, const void *bytes, DWORD size, DHCPCAPI_PARAMS *option)
{
	out->needed += size;
	if ((SIZE_T)(out->end - out->at) < size)
		return;
	memcpy(out->at, bytes, size);
	if (!option->nBytesData)
		option->Data = out->at;
	option->nBytesData += size;
	out->at += size;
}

static void put_address(room *out, const SOCKET_ADDRESS *address, DHCPCAPI_PARAMS *option)
{
	if (address->lpSockaddr && address->lpSockaddr->sa_family == AF_INET)
		put(out, &((const struct sockaddr_in *)address->lpSockaddr)->sin_addr, 4, option);
}

static void answer(const IP_ADAPTER_ADDRESSES *adapter, DHCPCAPI_PARAMS *option, room *out)
{
	const IP_ADAPTER_DNS_SERVER_ADDRESS *server;
	const IP_ADAPTER_GATEWAY_ADDRESS *gateway;
	const IP_ADAPTER_UNICAST_ADDRESS *own = adapter->FirstUnicastAddress;
	char domain[256];
	switch (option->OptionId) {
	case OPTION_SUBNET_MASK:
		while (own && (!own->Address.lpSockaddr || own->Address.lpSockaddr->sa_family != AF_INET))
			own = own->Next;
		if (own) {
			const DWORD mask = own->OnLinkPrefixLength ? htonl(~0u << (32 - min(own->OnLinkPrefixLength, 32))) : 0;
			put(out, &mask, sizeof mask, option);
		}
		break;
	case OPTION_ROUTER_ADDRESS:
		for (gateway = adapter->FirstGatewayAddress; gateway; gateway = gateway->Next)
			put_address(out, &gateway->Address, option);
		break;
	case OPTION_DOMAIN_NAME_SERVERS:
		for (server = adapter->FirstDnsServerAddress; server; server = server->Next)
			put_address(out, &server->Address, option);
		break;
	case OPTION_DOMAIN_NAME:
		if (adapter->DnsSuffix && *adapter->DnsSuffix && WideCharToMultiByte(CP_ACP, 0, adapter->DnsSuffix, -1, domain, sizeof domain, NULL, NULL))
			put(out, domain, lstrlenA(domain) + 1, option);
		break;
	}
}

static IP_ADAPTER_ADDRESSES *adapters(void)
{
	IP_ADAPTER_ADDRESSES *list = NULL;
	ULONG size = 16384, status;
	do {
		LocalFree(list);
		if (!(list = LocalAlloc(LPTR, size)))
			return NULL;
		status = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS, NULL, list, &size);
	} while (status == ERROR_BUFFER_OVERFLOW);
	if (!status)
		return list;
	LocalFree(list);
	return NULL;
}

static BOOL named(const IP_ADAPTER_ADDRESSES *adapter, const WCHAR *name)
{
	WCHAR wide[MAX_ADAPTER_NAME_LENGTH + 4];
	return MultiByteToWideChar(CP_ACP, 0, adapter->AdapterName, -1, wide, ARRAYSIZE(wide)) && !lstrcmpiW(wide, name);
}

EXPORT DWORD WINAPI DhcpCApiInitialize(LPDWORD version)
{
	if (version)
		*version = 2;
	return ERROR_SUCCESS;
}
