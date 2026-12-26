/* The host's IPv4 addresses, routes and neighbours as iphlpapi's tables give them, an ICMP echo to the loopback address in each form,
   and Winsock's older name lookups. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>

static const ULONG loopback = 0x0100007f;

static BOOL holds(const HOSTENT *host, ULONG address)
{
	if (!host || host->h_addrtype != AF_INET || host->h_length != 4 || !host->h_name || !host->h_aliases || !host->h_addr_list)
		return FALSE;
	for (char **at = host->h_addr_list; *at; ++at)
		if (*(const ULONG *)*at == address)
			return TRUE;
	return FALSE;
}

static BOOL answered(const ICMP_ECHO_REPLY *reply, const char *data, WORD size)
{
	if (reply->Address != loopback || reply->Status != IP_SUCCESS || reply->DataSize != size || !reply->Data || !reply->Options.Ttl)
		return FALSE;
	for (WORD at = 0; at < size; ++at)
		if (((const char *)reply->Data)[at] != data[at])
			return FALSE;
	return TRUE;
}

int raven_entry(void)
{
	static BYTE buffer[65536], reply[512];
	ULONG size = 0;
	if (GetIpAddrTable(NULL, &size, FALSE) != ERROR_INSUFFICIENT_BUFFER || size < sizeof(MIB_IPADDRTABLE) || size > sizeof(buffer))
		return 1;
	const MIB_IPADDRTABLE *addresses = (const MIB_IPADDRTABLE *)buffer;
	if (GetIpAddrTable((MIB_IPADDRTABLE *)buffer, &size, TRUE) != NO_ERROR || size != 4 + addresses->dwNumEntries * sizeof(MIB_IPADDRROW))
		return 2;
	MIB_IPADDRTABLE *given = NULL;
	DWORD(WINAPI *from_stack)(MIB_IPADDRTABLE **, BOOL, HANDLE, DWORD) =
		(void *)GetProcAddress(GetModuleHandleW(L"iphlpapi.dll"), "AllocateAndGetIpAddrTableFromStack");
	if (!from_stack || from_stack(&given, TRUE, GetProcessHeap(), 0) || !given || given->dwNumEntries != addresses->dwNumEntries ||
		given->table[0].dwAddr != addresses->table[0].dwAddr || !HeapFree(GetProcessHeap(), 0, given))
		return 90;
	DWORD index = 0;
	for (DWORD at = 0; at < addresses->dwNumEntries; ++at)
		if (addresses->table[at].dwAddr == loopback && addresses->table[at].dwMask == 0xff)
			index = addresses->table[at].dwIndex;
	if (!index)
		return 3;

	size = sizeof(buffer);
	const MIB_IPFORWARDTABLE *routes = (const MIB_IPFORWARDTABLE *)buffer;
	if (GetIpForwardTable((MIB_IPFORWARDTABLE *)buffer, &size, TRUE) != NO_ERROR || size != 4 + routes->dwNumEntries * sizeof(MIB_IPFORWARDROW))
		return 4;
	MIB_IPFORWARDROW route;
	if (GetBestRoute(loopback, 0, &route) != NO_ERROR || route.dwForwardIfIndex != index || route.dwForwardDest != 0x7f || route.dwForwardMask != 0xff)
		return 5;
	/* A computer may know no neighbour. */
	size = sizeof(buffer);
	const DWORD neighbours = GetIpNetTable((MIB_IPNETTABLE *)buffer, &size, TRUE);
	if (neighbours != NO_ERROR && neighbours != ERROR_NO_DATA)
		return 6;
	char name[256];
	if (!if_indextoname(index, name) || if_nametoindex(name) != index || if_nametoindex("no such interface"))
		return 7;

	const HANDLE file = IcmpCreateFile();
	if (file == INVALID_HANDLE_VALUE)
		return 8;
	static const char data[] = "thirty-two bytes of an echo data";
	if (IcmpSendEcho(file, loopback, (void *)data, 32, NULL, reply, 8, 2000) || GetLastError() != IP_BUF_TOO_SMALL)
		return 9;
	if (IcmpSendEcho(file, loopback, (void *)data, 32, NULL, reply, sizeof(reply), 2000) != 1)
		return GetLastError() == ERROR_ACCESS_DENIED ? 10 : 11;
	if (!answered((const ICMP_ECHO_REPLY *)reply, data, 32) || IcmpParseReplies(reply, sizeof(reply)) != 1)
		return 12;
	const HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	reply[0] = 0;
	if (IcmpSendEcho2(file, event, NULL, NULL, loopback, (void *)data, 5, NULL, reply, sizeof(reply), 2000) || GetLastError() != ERROR_IO_PENDING ||
		WaitForSingleObject(event, 2000) != WAIT_OBJECT_0 || !answered((const ICMP_ECHO_REPLY *)reply, data, 5))
		return 13;
	if (!IcmpCloseHandle(file) || IcmpCloseHandle(file))
		return 14;

	WSADATA start;
	if (WSAStartup(MAKEWORD(2, 2), &start))
		return 15;
	if (!holds(gethostbyname("127.0.0.1"), loopback) || !holds(gethostbyname("localhost"), loopback))
		return 16;
	const HOSTENT *own = gethostbyname(NULL);
	if (!own || !own->h_name || !own->h_name[0] || !own->h_addr_list[0])
		return 17;
	const HOSTENT *found = gethostbyaddr((const char *)&loopback, 4, AF_INET);
	if (!holds(found, loopback) || gethostbyaddr((const char *)&loopback, 4, 99) || WSAGetLastError() != WSAEAFNOSUPPORT)
		return 18;
	/* Older programs import the lookup by its number. */
	if (GetProcAddress(GetModuleHandleW(L"ws2_32.dll"), (const char *)52) != (FARPROC)gethostbyname)
		return 19;
	return 0;
}
