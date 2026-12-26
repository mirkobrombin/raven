/* Winsock's lookups that answer with a window message, connecting by name, a socket shared through WSADuplicateSocket and the catalogue
   of providers. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <ws2spi.h>
#include <ws2tcpip.h>
#include <windows.h>

static const ULONG loopback = 0x0100007f;
static const UINT answered = WM_APP + 1;

/* The parameter of the message that answers the request, or 0xffffffff when none comes in time. */
static LPARAM wait_for(HWND window, HANDLE request)
{
	const ULONGLONG end = GetTickCount64() + 10000;
	MSG message;
	while (GetTickCount64() < end) {
		if (PeekMessageW(&message, window, answered, answered, PM_REMOVE))
			return message.wParam == (WPARAM)request ? message.lParam : -1;
		MsgWaitForMultipleObjects(0, NULL, FALSE, 100, QS_ALLINPUT);
	}
	return -1;
}

static int lookups(void)
{
	static char buffer[MAXGETHOSTSTRUCT];
	const HWND window = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
	if (!window)
		return 10;
	HANDLE request = WSAAsyncGetHostByName(window, answered, "localhost", buffer, sizeof(buffer));
	if (!request)
		return 11;
	LPARAM reply = wait_for(window, request);
	const HOSTENT *host = (const HOSTENT *)buffer;
	if (WSAGETASYNCERROR(reply) || !WSAGETASYNCBUFLEN(reply) || host->h_addrtype != AF_INET || host->h_length != 4 || !host->h_name[0] ||
		host->h_aliases[0] || *(const ULONG *)host->h_addr_list[0] != loopback)
		return 12;
	request = WSAAsyncGetHostByName(window, answered, "127.0.0.1", buffer, 8);
	reply = wait_for(window, request);
	if (WSAGETASYNCERROR(reply) != WSAENOBUFS || WSAGETASYNCBUFLEN(reply) <= 8)
		return 13;
	if (WSACancelAsyncRequest(request) != SOCKET_ERROR || WSAGetLastError() != WSAEALREADY || WSACancelAsyncRequest((HANDLE)0x7777) != SOCKET_ERROR ||
		WSAGetLastError() != WSAEINVAL)
		return 14;
	request = WSAAsyncGetServByName(window, answered, "no-such-service", "tcp", buffer, sizeof(buffer));
	if (!request || WSAGETASYNCERROR(wait_for(window, request)) != WSANO_DATA)
		return 15;
	DestroyWindow(window);
	return 0;
}

static int connections(void)
{
	WSAPROTOCOL_INFOW info;
	struct sockaddr_in name = {AF_INET}, peer;
	int size = sizeof(name);
	char byte = 'x';
	const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), caller = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	name.sin_addr.s_addr = loopback;
	if (bind(listener, (struct sockaddr *)&name, sizeof(name)) || listen(listener, 1) || getsockname(listener, (struct sockaddr *)&name, &size))
		return 20;
	WCHAR port[8];
	int at = 7;
	port[at] = 0;
	for (unsigned value = ntohs(name.sin_port); value; value /= 10)
		port[--at] = (WCHAR)(L'0' + value % 10);
	DWORD peer_size = sizeof(peer);
	if (!WSAConnectByNameW(caller, L"127.0.0.1", port + at, NULL, NULL, &peer_size, (struct sockaddr *)&peer, NULL, NULL) || peer.sin_port != name.sin_port)
		return 21;
	const SOCKET served = accept(listener, NULL, NULL);
	if (served == INVALID_SOCKET)
		return 22;
	if (WSADuplicateSocketW(served, GetCurrentProcessId(), &info) || info.iAddressFamily != AF_INET || info.iSocketType != SOCK_STREAM ||
		info.iProtocol != IPPROTO_TCP)
		return 23;
	const SOCKET shared = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &info, 0, 0);
	if (shared == INVALID_SOCKET || shared == served || closesocket(served))
		return 24;
	/* The connection lives as long as one of its sockets does. */
	if (send(shared, &byte, 1, 0) != 1 || recv(caller, &byte, 1, 0) != 1 || byte != 'x')
		return 25;
	if (WSASendDisconnect(caller, NULL) || recv(shared, &byte, 1, 0) != 0)
		return 26;
	if (WSADuplicateSocketW(served, GetCurrentProcessId(), &info) != SOCKET_ERROR || WSAGetLastError() != WSAENOTSOCK)
		return 27;
	closesocket(shared);
	closesocket(caller);
	/* The second address of the list is the one that listens. */
	struct sockaddr_in6 both[2] = {{AF_INET6}, {AF_INET6}};
	for (int index = 0; index < 2; ++index) {
		both[index].sin6_port = index ? name.sin_port : htons(1);
		both[index].sin6_addr.s6_addr[10] = both[index].sin6_addr.s6_addr[11] = 0xff;
		*(ULONG *)(both[index].sin6_addr.s6_addr + 12) = loopback;
	}
	struct {
		INT count;
		SOCKET_ADDRESS list[2];
	} addresses = {2, {{(struct sockaddr *)&both[0], sizeof(both[0])}, {(struct sockaddr *)&both[1], sizeof(both[1])}}};
	struct sockaddr_in6 reached = {0};
	DWORD reached_size = sizeof(reached), off = 0;
	const SOCKET lister = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
	if (lister != INVALID_SOCKET && !setsockopt(lister, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof(off)) &&
		(!WSAConnectByList(lister, (SOCKET_ADDRESS_LIST *)&addresses, NULL, NULL, &reached_size, (struct sockaddr *)&reached, NULL, NULL) || reached.sin6_port != name.sin_port))
		return 28;
	closesocket(lister);
	closesocket(listener);
	return 0;
}

static int catalogue(void)
{
	static BYTE buffer[8192];
	DWORD size = sizeof(buffer);
	INT error = -1, length = 260;
	WCHAR path[260];
	WCHAR own[256];
	GUID provider;
	const int count = WSCEnumProtocols(NULL, (WSAPROTOCOL_INFOW *)buffer, &size, &error);
	if (count < 2)
		return 30;
	provider = ((const WSAPROTOCOL_INFOW *)buffer)->ProviderId;
	if (WSCGetProviderPath(&provider, path, &length, &error) || error || !path[0])
		return 31;
	provider.Data1 ^= 1;
	if (WSCGetProviderPath(&provider, path, &length, &error) != SOCKET_ERROR || error != WSAEINVAL)
		return 32;
	size = 0;
	if (WSAEnumNameSpaceProvidersW(&size, NULL) != SOCKET_ERROR || WSAGetLastError() != WSAEFAULT || !size)
		return 33;
	if (WSAEnumNameSpaceProvidersW(&size, (WSANAMESPACE_INFOW *)buffer) != 1 || ((const WSANAMESPACE_INFOW *)buffer)->dwNameSpace != NS_DNS ||
		((const WSANAMESPACE_INFOW *)buffer)->lpszIdentifier[0] != L'T')
		return 34;
	return GetHostNameW(own, 256) || !own[0] ? 35 : 0;
}

int raven_entry(void)
{
	WSADATA start;
	if (WSAStartup(MAKEWORD(2, 2), &start))
		return 1;
	int failed = lookups();
	if (!failed)
		failed = connections();
	return failed ? failed : catalogue();
}
