/* The endpoints, counters, routes and interfaces iphlpapi lists, in the older and the newer forms, checked against sockets this program
   opens and against each other. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <stddef.h>

static const ULONG loopback = 0x0100007f;
static BYTE buffer[1 << 20];
static int told;

static void WINAPI changed(PVOID context, PMIB_IPINTERFACE_ROW row, MIB_NOTIFICATION_TYPE type)
{
	if (context == &told && !row && type == MibInitialNotification)
		++told;
}

/* A socket of the type bound to the loopback address; its port, in network order, is told. */
static SOCKET bound(int type, u_short *port)
{
	const SOCKET made = socket(AF_INET, type, 0);
	struct sockaddr_in name = {AF_INET};
	int size = sizeof(name);
	name.sin_addr.s_addr = loopback;
	if (made == INVALID_SOCKET || bind(made, (struct sockaddr *)&name, sizeof(name)) || getsockname(made, (struct sockaddr *)&name, &size))
		return INVALID_SOCKET;
	*port = name.sin_port;
	return made;
}

static int endpoints(void)
{
	u_short tcp_port, udp_port;
	const SOCKET tcp = bound(SOCK_STREAM, &tcp_port), udp = bound(SOCK_DGRAM, &udp_port);
	if (tcp == INVALID_SOCKET || udp == INVALID_SOCKET || listen(tcp, 1))
		return 10;
	DWORD size = 0, found = 0;
	if (GetTcpTable(NULL, &size, TRUE) != ERROR_INSUFFICIENT_BUFFER || size < 4 + sizeof(MIB_TCPROW))
		return 11;
	size = sizeof(buffer);
	const MIB_TCPTABLE *plain = (const MIB_TCPTABLE *)buffer;
	if (GetTcpTable((MIB_TCPTABLE *)buffer, &size, TRUE) != NO_ERROR || size != 4 + plain->dwNumEntries * sizeof(MIB_TCPROW))
		return 12;
	for (DWORD at = 0; at < plain->dwNumEntries; ++at)
		found += plain->table[at].dwLocalAddr == loopback && plain->table[at].dwLocalPort == tcp_port && plain->table[at].dwState == MIB_TCP_STATE_LISTEN;
	if (found != 1)
		return 13;
	size = sizeof(buffer);
	const MIB_TCPTABLE_OWNER_MODULE *owned = (const MIB_TCPTABLE_OWNER_MODULE *)buffer;
	if (GetExtendedTcpTable(buffer, &size, TRUE, AF_INET, TCP_TABLE_OWNER_MODULE_LISTENER, 0) != NO_ERROR ||
		size != offsetof(MIB_TCPTABLE_OWNER_MODULE, table) + owned->dwNumEntries * sizeof(MIB_TCPROW_OWNER_MODULE))
		return 14;
	for (DWORD at = 0; at < owned->dwNumEntries; ++at) {
		if (owned->table[at].dwState != MIB_TCP_STATE_LISTEN)
			return 15;
		found += owned->table[at].dwLocalPort == tcp_port && owned->table[at].dwOwningPid;
	}
	if (found != 2)
		return 16;
	size = sizeof(buffer);
	const MIB_TCPTABLE2 *second = (const MIB_TCPTABLE2 *)buffer;
	if (GetTcpTable2((MIB_TCPTABLE2 *)buffer, &size, FALSE) != NO_ERROR || size != 4 + second->dwNumEntries * sizeof(MIB_TCPROW2))
		return 17;
	size = sizeof(buffer);
	const MIB_UDPTABLE_OWNER_PID *datagrams = (const MIB_UDPTABLE_OWNER_PID *)buffer;
	if (GetExtendedUdpTable(buffer, &size, TRUE, AF_INET, UDP_TABLE_OWNER_PID, 0) != NO_ERROR ||
		size != 4 + datagrams->dwNumEntries * sizeof(MIB_UDPROW_OWNER_PID))
		return 18;
	for (DWORD at = 0; at < datagrams->dwNumEntries; ++at)
		found += datagrams->table[at].dwLocalAddr == loopback && datagrams->table[at].dwLocalPort == udp_port && datagrams->table[at].dwOwningPid;
	if (found != 3)
		return 19;
	size = sizeof(buffer);
	const MIB_UDPTABLE_OWNER_MODULE *modules = (const MIB_UDPTABLE_OWNER_MODULE *)buffer;
	if (GetExtendedUdpTable(buffer, &size, FALSE, AF_INET, UDP_TABLE_OWNER_MODULE, 0) != NO_ERROR ||
		size != offsetof(MIB_UDPTABLE_OWNER_MODULE, table) + modules->dwNumEntries * sizeof(MIB_UDPROW_OWNER_MODULE))
		return 20;
	size = sizeof(buffer);
	if (GetExtendedUdpTable(buffer, &size, FALSE, 99, UDP_TABLE_BASIC, 0) != ERROR_INVALID_PARAMETER)
		return 21;
	closesocket(tcp);
	closesocket(udp);
	return 0;
}

static int counters(void)
{
	MIB_IPSTATS ip;
	MIB_TCPSTATS tcp;
	MIB_UDPSTATS udp;
	MIB_ICMP icmp;
	if (GetIpStatistics(&ip) != NO_ERROR || !ip.dwNumIf || !ip.dwNumAddr || !ip.dwDefaultTTL || (ip.dwForwarding != 1 && ip.dwForwarding != 2))
		return 30;
	if (GetTcpStatistics(&tcp) != NO_ERROR || tcp.dwRtoMin > tcp.dwRtoMax || GetTcpStatisticsEx(&tcp, 99) != ERROR_INVALID_PARAMETER)
		return 31;
	if (GetUdpStatisticsEx(&udp, AF_INET) != NO_ERROR || GetIcmpStatistics(&icmp) != NO_ERROR || GetUdpStatistics(NULL) != ERROR_INVALID_PARAMETER)
		return 32;
	return 0;
}

static int interfaces(void)
{
	MIB_IPINTERFACE_TABLE *table;
	if (GetIpInterfaceTable(AF_INET, &table) != NO_ERROR || !table->NumEntries)
		return 40;
	NET_LUID luid = {0};
	ULONG index = 0;
	for (ULONG at = 0; at < table->NumEntries; ++at)
		if (table->Table[at].InterfaceLuid.Info.IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
			luid = table->Table[at].InterfaceLuid;
			index = table->Table[at].InterfaceIndex;
		}
	FreeMibTable(table);
	if (!index)
		return 41;
	GUID guid;
	NET_LUID back;
	WCHAR alias[257];
	if (ConvertInterfaceLuidToGuid(&luid, &guid) != NO_ERROR || ConvertInterfaceGuidToLuid(&guid, &back) != NO_ERROR || back.Value != luid.Value)
		return 42;
	if (ConvertInterfaceLuidToAlias(&luid, alias, 1) != ERROR_NOT_ENOUGH_MEMORY || ConvertInterfaceLuidToAlias(&luid, alias, 257) != NO_ERROR ||
		ConvertInterfaceAliasToLuid(alias, &back) != NO_ERROR || back.Value != luid.Value)
		return 43;
	MIB_IPINTERFACE_ROW row;
	InitializeIpInterfaceEntry(&row);
	row.Family = AF_INET;
	row.InterfaceIndex = index;
	if (GetIpInterfaceEntry(&row) != NO_ERROR || row.InterfaceLuid.Value != luid.Value || !row.NlMtu || !row.Connected)
		return 44;
	MIB_UNICASTIPADDRESS_ROW address;
	InitializeUnicastIpAddressEntry(&address);
	address.Address.Ipv4.sin_family = AF_INET;
	address.Address.Ipv4.sin_addr.s_addr = loopback;
	address.InterfaceLuid = luid;
	if (GetUnicastIpAddressEntry(&address) != NO_ERROR || address.OnLinkPrefixLength != 8 || address.InterfaceIndex != index)
		return 45;
	MIB_IPFORWARD_TABLE2 *routes;
	if (GetIpForwardTable2(AF_UNSPEC, &routes) != NO_ERROR || !routes->NumEntries)
		return 46;
	BOOL found = FALSE;
	for (ULONG at = 0; at < routes->NumEntries; ++at)
		if (routes->Table[at].InterfaceIndex == index && routes->Table[at].DestinationPrefix.Prefix.si_family == AF_INET) {
			MIB_IPFORWARD_ROW2 same = routes->Table[at];
			same.Metric = 12345;
			found = same.DestinationPrefix.PrefixLength == 8 && same.Loopback && GetIpForwardEntry2(&same) == NO_ERROR && same.Metric != 12345;
		}
	FreeMibTable(routes);
	if (!found)
		return 47;
	MIB_IPNET_TABLE2 *neighbours;
	if (GetIpNetTable2(AF_UNSPEC, &neighbours) != NO_ERROR)
		return 48;
	FreeMibTable(neighbours);
	HANDLE notification = NULL;
	if (NotifyIpInterfaceChange(AF_UNSPEC, changed, &told, TRUE, &notification) != NO_ERROR || told != 1 || CancelMibChangeNotify2(notification) != NO_ERROR)
		return 49;
	return 0;
}

int raven_entry(void)
{
	WSADATA start;
	if (WSAStartup(MAKEWORD(2, 2), &start))
		return 1;
	int failed = endpoints();
	if (!failed)
		failed = counters();
	return failed ? failed : interfaces();
}
