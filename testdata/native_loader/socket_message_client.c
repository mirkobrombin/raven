#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0600
#include <winsock2.h>
#include <windows.h>
#include <mswsock.h>
#include <ws2tcpip.h>

static void zero(void *address, unsigned size)
{
	for (unsigned index = 0; index < size; ++index) ((BYTE *)address)[index] = 0;
}

static int received(SOCKET socket, int length)
{
	char bytes[32];
	const char expected[] = "first-second";
	if (recv(socket, bytes, sizeof(bytes), 0) != length) return 0;
	for (int index = 0; index < length; ++index) if (bytes[index] != expected[index]) return 0;
	return 1;
}

static int rejected(LPFN_WSASENDMSG send_message, SOCKET socket, WSAMSG *message, DWORD flags, int error)
{
	DWORD sent = 0xcccccccc;
	return send_message(socket, message, flags, &sent, NULL, NULL) == SOCKET_ERROR &&
		WSAGetLastError() == error && sent == 0xcccccccc;
}

static int datagrams(int family)
{
	SOCKET receiver = socket(family, SOCK_DGRAM, IPPROTO_UDP);
	SOCKET sender = WSASocketW(family, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, WSA_FLAG_OVERLAPPED);
	SOCKADDR_STORAGE address;
	int address_size = family == AF_INET ? sizeof(SOCKADDR_IN) : sizeof(SOCKADDR_IN6);
	zero(&address, sizeof(address));
	address.ss_family = (USHORT)family;
	if (family == AF_INET) ((SOCKADDR_IN *)&address)->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	else ((SOCKADDR_IN6 *)&address)->sin6_addr.s6_addr[15] = 1;
	if (receiver == INVALID_SOCKET || sender == INVALID_SOCKET ||
		bind(receiver, (SOCKADDR *)&address, address_size) || getsockname(receiver, (SOCKADDR *)&address, &address_size)) return 10;
	LPFN_WSASENDMSG send_message = NULL;
	GUID guid = WSAID_WSASENDMSG;
	DWORD returned = 0;
	if (WSAIoctl(sender, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid), &send_message,
		sizeof(send_message), &returned, NULL, NULL) || !send_message || returned != sizeof(send_message) ||
		(FARPROC)send_message != GetProcAddress(GetModuleHandleW(L"ws2_32.dll"), "WSASendMsg")) return 11;
	WSABUF buffers[2] = {{6, "first-"}, {6, "second"}};
	WSAMSG message;
	zero(&message, sizeof(message));
	message.name = (SOCKADDR *)&address;
	message.namelen = address_size;
	message.lpBuffers = buffers;
	message.dwBufferCount = 2;
	message.dwFlags = 0xdeadbeef;
	DWORD sent = 0;
	if (send_message(sender, &message, 0, &sent, NULL, NULL) || sent != 12 ||
		message.dwFlags != 0xdeadbeef || !received(receiver, 12)) return 12;
	LPFN_WSARECVMSG receive_message = NULL;
	GUID receive_guid = WSAID_WSARECVMSG;
	char bytes[16];
	SOCKADDR_STORAGE source;
	WSABUF receive_buffer = {sizeof(bytes), bytes};
	WSAMSG incoming;
	zero(&incoming, sizeof(incoming));
	incoming.name = (SOCKADDR *)&source;
	incoming.namelen = sizeof(source);
	incoming.lpBuffers = &receive_buffer;
	incoming.dwBufferCount = 1;
	DWORD read = 0;
	if (WSAIoctl(receiver, SIO_GET_EXTENSION_FUNCTION_POINTER, &receive_guid, sizeof(receive_guid), &receive_message,
		sizeof(receive_message), &returned, NULL, NULL) || !receive_message ||
		send_message(sender, &message, 0, &sent, NULL, NULL) || receive_message(receiver, &incoming, &read, NULL, NULL) ||
		read != 12 || bytes[6] != 's' || source.ss_family != family || incoming.Control.len) return 33;
	union { WSACMSGHDR aligned; char bytes[128]; } control;
	zero(&control, sizeof(control));
	message.Control.buf = control.bytes;
	const unsigned packet_size = family == AF_INET ? sizeof(IN_PKTINFO) : sizeof(IN6_PKTINFO);
	message.Control.len = WSA_CMSG_SPACE(packet_size);
	WSACMSGHDR *header = WSA_CMSG_FIRSTHDR(&message);
	header->cmsg_len = WSA_CMSG_LEN(packet_size);
	header->cmsg_level = family == AF_INET ? IPPROTO_IP : IPPROTO_IPV6;
	header->cmsg_type = family == AF_INET ? IP_PKTINFO : IPV6_PKTINFO;
	if (family == AF_INET) ((IN_PKTINFO *)WSA_CMSG_DATA(header))->ipi_addr = ((SOCKADDR_IN *)&address)->sin_addr;
	else ((IN6_PKTINFO *)WSA_CMSG_DATA(header))->ipi6_addr = ((SOCKADDR_IN6 *)&address)->sin6_addr;
	if (send_message(sender, &message, 0, &sent, NULL, NULL) || sent != 12 || !received(receiver, 12)) return 13;
	zero(&control, sizeof(control));
	message.Control.len = WSA_CMSG_SPACE(sizeof(INT));
	header->cmsg_len = WSA_CMSG_LEN(sizeof(INT));
	header->cmsg_level = family == AF_INET ? IPPROTO_IP : IPPROTO_IPV6;
	header->cmsg_type = family == AF_INET ? IP_ECN : IPV6_ECN;
	*(INT *)WSA_CMSG_DATA(header) = 2;
	if (send_message(sender, &message, 0, &sent, NULL, NULL) || !received(receiver, 12)) return 14;
	message.Control.len = 0;
	message.Control.buf = NULL;
	OVERLAPPED overlapped;
	zero(&overlapped, sizeof(overlapped));
	overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	HANDLE port = CreateIoCompletionPort((HANDLE)sender, NULL, 0x1234, 0);
	if (!overlapped.hEvent || !port || send_message(sender, &message, 0, &sent, &overlapped, NULL) ||
		sent != 12 || WaitForSingleObject(overlapped.hEvent, 1000) != WAIT_OBJECT_0 || !received(receiver, 12)) return 15;
	ULONG_PTR key = 0;
	OVERLAPPED *completion = NULL;
	DWORD flags = 99;
	if (!GetQueuedCompletionStatus(port, &sent, &key, &completion, 1000) || sent != 12 || key != 0x1234 ||
		completion != &overlapped || !WSAGetOverlappedResult(sender, &overlapped, &sent, FALSE, &flags) || sent != 12 || flags) return 16;
	CloseHandle(overlapped.hEvent);
	CloseHandle(port);
	if (connect(sender, (SOCKADDR *)&address, address_size)) return 17;
	message.name = NULL;
	message.namelen = 0;
	if (send_message(sender, &message, 0, &sent, NULL, NULL) || !received(receiver, 12)) return 18;
	buffers[0].len = 0;
	message.dwBufferCount = 1;
	if (send_message(sender, &message, 0, &sent, NULL, NULL) || sent || !received(receiver, 0)) return 19;
	buffers[0].len = 6;
	message.dwBufferCount = 2;
	if (!rejected(send_message, INVALID_SOCKET, &message, 0, WSAENOTSOCK) ||
		!rejected(send_message, sender, (WSAMSG *)1, 0, WSAEFAULT) ||
		!rejected(send_message, sender, &message, MSG_PEEK, WSAEOPNOTSUPP)) return 20;
	message.dwBufferCount = 65;
	if (!rejected(send_message, sender, &message, 0, WSAENOBUFS)) return 21;
	message.dwBufferCount = 2;
	buffers[0].buf = (char *)1;
	if (!rejected(send_message, sender, &message, 0, WSAEFAULT)) return 22;
	buffers[0].buf = "first-";
	message.Control.len = 1;
	if (!rejected(send_message, sender, &message, 0, WSAEFAULT)) return 23;
	message.Control.buf = control.bytes;
	message.Control.len = sizeof(WSACMSGHDR);
	header->cmsg_len = sizeof(WSACMSGHDR) - 1;
	if (!rejected(send_message, sender, &message, 0, WSAEINVAL)) return 24;
	header->cmsg_len = sizeof(WSACMSGHDR);
	header->cmsg_type = 0x1234;
	if (!rejected(send_message, sender, &message, 0, WSAENOPROTOOPT)) return 25;
	message.Control.len = 0;
	if (send_message(sender, &message, 0, NULL, NULL, NULL) != SOCKET_ERROR || WSAGetLastError() != WSAEFAULT) return 26;
	message.name = NULL;
	message.namelen = address_size;
	if (!rejected(send_message, sender, &message, 0, WSAEFAULT)) return 27;
	message.namelen = 0;
	if (send_message(sender, &message, 0, &sent, NULL, (LPWSAOVERLAPPED_COMPLETION_ROUTINE)(ULONG_PTR)1) != SOCKET_ERROR ||
		WSAGetLastError() != WSAEOPNOTSUPP) return 29;
	SOCKET stream = socket(family, SOCK_STREAM, IPPROTO_TCP);
	if (stream == INVALID_SOCKET || !rejected(send_message, stream, &message, 0, WSAEOPNOTSUPP)) return 30;
	closesocket(stream);
	DWORD *protected_out = VirtualAlloc(NULL, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE), protection;
	if (!protected_out) return 31;
	*protected_out = 0xcccccccc;
	if (!VirtualProtect(protected_out, 4096, PAGE_READONLY, &protection) ||
		send_message(sender, &message, 0, protected_out, NULL, NULL) != SOCKET_ERROR || WSAGetLastError() != WSAEFAULT ||
		*protected_out != 0xcccccccc || !VirtualFree(protected_out, 0, MEM_RELEASE)) return 32;
	ULONG nonblocking = 1;
	char byte;
	if (ioctlsocket(receiver, FIONBIO, &nonblocking) || recv(receiver, &byte, 1, 0) != SOCKET_ERROR || WSAGetLastError() != WSAEWOULDBLOCK) return 28;
	closesocket(sender);
	closesocket(receiver);
	return 0;
}

static int network_event(SOCKET socket, HANDLE event, long expected)
{
	WSANETWORKEVENTS events;
	if (WaitForSingleObject(event, 1000) != WAIT_OBJECT_0 || WSAEnumNetworkEvents(socket, event, &events) ||
		events.lNetworkEvents != expected) return 0;
	for (unsigned index = 0; index < FD_MAX_EVENTS; ++index)
		if (events.iErrorCode[index]) return 0;
	return 1;
}

static int selected_events(void)
{
	SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	SOCKADDR_IN address;
	zero(&address, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int size = sizeof(address);
	HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!event || listener == INVALID_SOCKET || client == INVALID_SOCKET || bind(listener, (SOCKADDR *)&address, size) ||
		getsockname(listener, (SOCKADDR *)&address, &size) || listen(listener, 2) || WSAEventSelect(listener, event, FD_ACCEPT | FD_READ | FD_WRITE) ||
		connect(client, (SOCKADDR *)&address, size) || !network_event(listener, event, FD_ACCEPT)) return 40;
	/* The accepted socket inherits the listener's selection and its non-blocking mode, without a WSAEventSelect of its own: it reports
	 * FD_WRITE first and FD_READ when data comes. FD_READ and FD_WRITE are selected on the listener only for this; a listening socket
	 * reports neither. */
	SOCKET server = accept(listener, NULL, NULL);
	closesocket(listener);
	if (server == INVALID_SOCKET || !network_event(server, event, FD_WRITE)) return 34;
	char empty;
	if (recv(server, &empty, 1, 0) != SOCKET_ERROR || WSAGetLastError() != WSAEWOULDBLOCK) return 35;
	if (send(client, "x", 1, 0) != 1 || !network_event(server, event, FD_READ) || recv(server, &empty, 1, 0) != 1 || empty != 'x') return 36;
	if (WSAEventSelect(server, event, FD_READ | FD_WRITE | FD_CLOSE) ||
		!network_event(server, event, FD_WRITE)) return 41;
	WSANETWORKEVENTS events;
	for (unsigned index = 0; index < 1000; ++index) {
		Sleep(0);
		if (WSAEnumNetworkEvents(server, event, &events) || events.lNetworkEvents ||
			WaitForSingleObject(event, 0) != WAIT_TIMEOUT) return 42;
	}
	if (send(client, "ab", 2, 0) != 2 || !network_event(server, event, FD_READ) ||
		WSAEnumNetworkEvents(server, event, &events) || events.lNetworkEvents) return 43;
	char byte;
	if (recv(server, &byte, 1, 0) != 1 || byte != 'a' || !network_event(server, event, FD_READ) ||
		recv(server, &byte, 1, 0) != 1 || byte != 'b') return 44;
	if (WSAEventSelect(server, NULL, 0) || send(client, "c", 1, 0) != 1) return 45;
	Sleep(10);
	if (WaitForSingleObject(event, 0) != WAIT_TIMEOUT || WSAEnumNetworkEvents(server, event, &events) ||
		events.lNetworkEvents || WSAEventSelect(server, event, FD_READ | FD_CLOSE) ||
		!network_event(server, event, FD_READ) || recv(server, &byte, 1, 0) != 1 || byte != 'c') return 46;
	if (closesocket(client) || !network_event(server, event, FD_CLOSE) ||
		WSAEnumNetworkEvents(server, event, &events) || events.lNetworkEvents ||
		WaitForSingleObject(event, 0) != WAIT_TIMEOUT) return 47;
	closesocket(server);
	CloseHandle(event);
	return 0;
}

/* A listener made non-blocking with FIONBIO alone, with no selection, still hands its mode to the sockets it accepts. */
static int nonblocking_accept(void)
{
	SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	SOCKADDR_IN address;
	zero(&address, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int size = sizeof(address);
	u_long on = 1;
	if (listener == INVALID_SOCKET || client == INVALID_SOCKET || bind(listener, (SOCKADDR *)&address, size) ||
		getsockname(listener, (SOCKADDR *)&address, &size) || listen(listener, 1) || ioctlsocket(listener, FIONBIO, &on) ||
		connect(client, (SOCKADDR *)&address, size)) return 37;
	SOCKET server = INVALID_SOCKET;
	for (unsigned attempt = 0; attempt < 500 && server == INVALID_SOCKET; ++attempt) {
		server = accept(listener, NULL, NULL);
		if (server == INVALID_SOCKET && WSAGetLastError() != WSAEWOULDBLOCK) return 38;
		if (server == INVALID_SOCKET) Sleep(10);
	}
	if (server == INVALID_SOCKET) return 48;
	/* Without the inherited mode this recv blocks, so a regression shows as the test's timeout rather than a code. */
	char byte;
	if (recv(server, &byte, 1, 0) != SOCKET_ERROR || WSAGetLastError() != WSAEWOULDBLOCK) return 39;
	closesocket(server);
	closesocket(client);
	closesocket(listener);
	return 0;
}

/* An accepted socket reports FD_CLOSE through the selection it inherits, with no WSAEventSelect of its own. */
static int inherited_close(void)
{
	SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	SOCKADDR_IN address;
	zero(&address, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int size = sizeof(address);
	HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!event || listener == INVALID_SOCKET || client == INVALID_SOCKET || bind(listener, (SOCKADDR *)&address, size) ||
		getsockname(listener, (SOCKADDR *)&address, &size) || listen(listener, 1) || WSAEventSelect(listener, event, FD_ACCEPT | FD_CLOSE) ||
		connect(client, (SOCKADDR *)&address, size) || !network_event(listener, event, FD_ACCEPT)) return 49;
	SOCKET server = accept(listener, NULL, NULL);
	closesocket(listener);
	if (server == INVALID_SOCKET || closesocket(client) || !network_event(server, event, FD_CLOSE)) return 57;
	closesocket(server);
	CloseHandle(event);
	return 0;
}

static int selected_batch(void)
{
	SOCKET sockets[8];
	HANDLE events[8];
	SOCKADDR_IN addresses[8];
	for (unsigned index = 0; index < 8; ++index) {
		zero(&addresses[index], sizeof(addresses[index]));
		addresses[index].sin_family = AF_INET;
		addresses[index].sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		int size = sizeof(addresses[index]);
		sockets[index] = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		events[index] = CreateEventW(NULL, TRUE, FALSE, NULL);
		if (sockets[index] == INVALID_SOCKET || !events[index] ||
			bind(sockets[index], (SOCKADDR *)&addresses[index], size) ||
			getsockname(sockets[index], (SOCKADDR *)&addresses[index], &size) ||
			WSAEventSelect(sockets[index], events[index], FD_READ)) return 50;
	}
	for (unsigned round = 0; round < 3; ++round) {
		for (unsigned turn = 0; turn < 256; ++turn) Sleep(0);
		for (unsigned index = round; index < 8; ++index)
			if (WaitForSingleObject(events[index], 0) != WAIT_TIMEOUT) return 55;
		for (unsigned index = round; index < 8; ++index)
			if (sendto(sockets[index], "x", 1, 0, (SOCKADDR *)&addresses[index], sizeof(addresses[index])) != 1) return 51;
		if (WaitForMultipleObjects(8 - round, events + round, TRUE, 1000) != WAIT_OBJECT_0) return 52;
		for (unsigned index = round; index < 8; ++index) {
			WSANETWORKEVENTS found;
			char byte;
			if (WSAEnumNetworkEvents(sockets[index], events[index], &found) || found.lNetworkEvents != FD_READ ||
				found.iErrorCode[FD_READ_BIT] || recv(sockets[index], &byte, 1, 0) != 1 || byte != 'x' ||
				WSAEnumNetworkEvents(sockets[index], events[index], &found) || found.lNetworkEvents ||
				WaitForSingleObject(events[index], 0) != WAIT_TIMEOUT) return 53;
		}
		if (WSAEventSelect(sockets[round], NULL, 0) || closesocket(sockets[round]) || !CloseHandle(events[round])) return 54;
	}
	for (unsigned index = 3; index < 8; ++index) {
		closesocket(sockets[index]);
		CloseHandle(events[index]);
	}
	return 0;
}

#ifdef _WIN64
static HANDLE callback_done;
static volatile DWORD callback_error = 0xcccccccc, callback_bytes;
static LPOVERLAPPED volatile callback_operation;

static VOID CALLBACK operation_finished(DWORD error, DWORD bytes, LPOVERLAPPED operation)
{
	callback_error = error;
	callback_bytes = bytes;
	callback_operation = operation;
	SetEvent(callback_done);
}
#endif

/* A server the way Analysis Services is one: an exclusive listening port, connections taken with AcceptEx together with their first
 * data, finished through a completion port. */
static int accepted_with_data(void)
{
	GUID accept_id = WSAID_ACCEPTEX, addresses_id = WSAID_GETACCEPTEXSOCKADDRS;
	LPFN_ACCEPTEX accept_ex = NULL;
	LPFN_GETACCEPTEXSOCKADDRS accept_addresses = NULL;
	SOCKET listener = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
	SOCKET accepted = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
	SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	SOCKADDR_IN address;
	int address_size = sizeof(address);
	DWORD done = 0, exclusive = 1, connect_time = 0;
	int length = sizeof(connect_time);
	if (listener == INVALID_SOCKET || accepted == INVALID_SOCKET || client == INVALID_SOCKET) return 60;
	if (WSAIoctl(listener, SIO_GET_EXTENSION_FUNCTION_POINTER, &accept_id, sizeof(accept_id), &accept_ex, sizeof(accept_ex), &done, NULL, NULL) ||
		WSAIoctl(listener, SIO_GET_EXTENSION_FUNCTION_POINTER, &addresses_id, sizeof(addresses_id), &accept_addresses, sizeof(accept_addresses),
			&done, NULL, NULL) || !accept_ex || !accept_addresses) return 61;
	zero(&address, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&exclusive, sizeof(exclusive)) ||
		bind(listener, (SOCKADDR *)&address, sizeof(address)) || getsockname(listener, (SOCKADDR *)&address, &address_size) ||
		listen(listener, SOMAXCONN)) return 62;
	if (getsockopt(accepted, SOL_SOCKET, SO_CONNECT_TIME, (char *)&connect_time, &length) || connect_time != 0xffffffff) return 63;
	HANDLE port = CreateIoCompletionPort((HANDLE)listener, NULL, 7, 0);
	char buffer[5 + 2 * (sizeof(SOCKADDR_IN) + 16)];
	OVERLAPPED operation;
	zero(&operation, sizeof(operation));
	if (!port) return 64;
	if (accept_ex(listener, accepted, buffer, 5, sizeof(SOCKADDR_IN) + 16, sizeof(SOCKADDR_IN) + 16, &done, &operation) ||
		WSAGetLastError() != ERROR_IO_PENDING) return 65;
	if (WSAConnect(client, (SOCKADDR *)&address, sizeof(address), NULL, NULL, NULL, NULL)) return 66;
	/* Connected, the operation still waits for the first data. */
	DWORD bytes = 0;
	ULONG_PTR key = 0;
	LPOVERLAPPED finished = NULL;
	if (GetQueuedCompletionStatus(port, &bytes, &key, &finished, 200) || GetLastError() != WAIT_TIMEOUT) return 67;
	if (send(client, "hello", 5, 0) != 5 || !GetQueuedCompletionStatus(port, &bytes, &key, &finished, 5000) || bytes != 5 || key != 7 ||
		finished != &operation || buffer[0] != 'h' || buffer[4] != 'o') return 68;
	/* The accepted socket takes the listener's context, as a server does before it answers, and then answers. */
	char reply[3] = {0};
	if (setsockopt(accepted, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT, (const char *)&listener, sizeof(listener)) ||
		send(accepted, "ok", 2, 0) != 2 || recv(client, reply, 2, 0) != 2 || reply[0] != 'o' || reply[1] != 'k') return 76;
	SOCKADDR *local, *remote;
	int local_size = 0, remote_size = 0;
	accept_addresses(buffer, 5, sizeof(SOCKADDR_IN) + 16, sizeof(SOCKADDR_IN) + 16, &local, &local_size, &remote, &remote_size);
	if (local->sa_family != AF_INET || remote->sa_family != AF_INET || ((SOCKADDR_IN *)local)->sin_port != address.sin_port) return 69;
	char text[64];
	DWORD text_size = sizeof(text);
	if (WSAAddressToStringA(local, local_size, NULL, text, &text_size) || text[0] != '1' || text[3] != '.' || text_size < 12) return 70;
	DWORD small = 2;
	if (WSAAddressToStringA(local, local_size, NULL, text, &small) != SOCKET_ERROR || WSAGetLastError() != WSAEFAULT || small != text_size)
		return 71;
	closesocket(client);
	closesocket(accepted);
	closesocket(listener);
	CloseHandle(port);
#ifdef _WIN64
	/* The same through the thread pool: a callback bound to the listening socket runs on one of its threads. Its threads are those of
	 * the guest RTL, which 32-bit programs do not have. */
	listener = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
	accepted = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
	client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	address.sin_port = 0;
	address_size = sizeof(address);
	callback_done = CreateEventW(NULL, TRUE, FALSE, NULL);
	zero(&operation, sizeof(operation));
	if (bind(listener, (SOCKADDR *)&address, sizeof(address)) || getsockname(listener, (SOCKADDR *)&address, &address_size) ||
		listen(listener, SOMAXCONN) || !BindIoCompletionCallback((HANDLE)listener, operation_finished, 0)) return 72;
	if (accept_ex(listener, accepted, buffer, 5, sizeof(SOCKADDR_IN) + 16, sizeof(SOCKADDR_IN) + 16, &done, &operation) ||
		WSAGetLastError() != ERROR_IO_PENDING) return 73;
	if (connect(client, (SOCKADDR *)&address, sizeof(address)) || send(client, "again", 5, 0) != 5) return 74;
	if (WaitForSingleObject(callback_done, 5000) || callback_error || callback_bytes != 5 || callback_operation != &operation ||
		buffer[0] != 'a') return 75;
	closesocket(client);
	closesocket(accepted);
	closesocket(listener);
	CloseHandle(callback_done);
#endif
	return 0;
}

static int same_text(const char *text, const char *expected)
{
	while (*text && *text == *expected) ++text, ++expected;
	return *text == *expected;
}

static int same_wide(const WCHAR *text, const char *expected)
{
	while (*text && *text == (WCHAR)*expected) ++text, ++expected;
	return *text == (WCHAR)*expected;
}

/* inet_ntop and inet_pton, narrow and wide, for both families, with their failures. */
static int address_text(void)
{
	IN_ADDR four;
	IN6_ADDR six;
	char text[INET6_ADDRSTRLEN];
	WCHAR wide[INET6_ADDRSTRLEN];
	BYTE expected_six[16] = {0x20, 0x01, 0x0d, 0xb8};
	expected_six[15] = 1;
	if (inet_pton(AF_INET, "192.168.1.20", &four) != 1 || four.s_addr != htonl(0xc0a80114)) return 80;
	if (inet_ntop(AF_INET, &four, text, sizeof(text)) != text || !same_text(text, "192.168.1.20")) return 81;
	if (InetPtonW(AF_INET6, L"2001:db8::1", &six) != 1) return 82;
	for (int index = 0; index < 16; ++index) if (six.s6_addr[index] != expected_six[index]) return 83;
	if (InetNtopW(AF_INET6, &six, wide, INET6_ADDRSTRLEN) != wide || !same_wide(wide, "2001:db8::1")) return 84;
	if (inet_pton(AF_INET, "300.1.2.3", &four) != 0) return 85;
	if (inet_pton(12345, "1.2.3.4", &four) != -1 || WSAGetLastError() != WSAEAFNOSUPPORT) return 86;
	if (inet_ntop(AF_INET, &four, text, 4) != NULL || WSAGetLastError() != ERROR_INVALID_PARAMETER) return 87;
	if (inet_ntop(12345, &four, text, sizeof(text)) != NULL || WSAGetLastError() != WSAEAFNOSUPPORT) return 88;
	return 0;
}

/* WSAAccept takes the connection when no condition is given; otherwise it asks the condition, with the caller's address, the listener's
   address and the callback data, and refuses the connection the condition rejects. */
static SOCKADDR_IN caller_seen, callee_seen;
static DWORD_PTR data_seen;

static void copy_address(SOCKADDR_IN *to, const WSABUF *from)
{
	for (unsigned index = 0; index < sizeof(*to); ++index) ((BYTE *)to)[index] = ((const BYTE *)from->buf)[index];
}

static int CALLBACK take_or_refuse(WSABUF *caller, WSABUF *caller_data, QOS *flow, QOS *group_flow, WSABUF *callee, WSABUF *callee_data,
	GROUP *group, DWORD_PTR data)
{
	data_seen = data;
	if (!caller || caller->len < sizeof(SOCKADDR_IN) || !callee || callee->len < sizeof(SOCKADDR_IN)) return CF_REJECT;
	copy_address(&caller_seen, caller);
	copy_address(&callee_seen, callee);
	return data == 1 ? CF_ACCEPT : CF_REJECT;
}

static int conditional_accept(void)
{
	SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	SOCKET clients[3] = {socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
	SOCKADDR_IN address, local, peer;
	zero(&address, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int size = sizeof(address);
	if (listener == INVALID_SOCKET || bind(listener, (SOCKADDR *)&address, size) || getsockname(listener, (SOCKADDR *)&address, &size) ||
		listen(listener, 4)) return 89;
	for (int index = 0; index < 3; ++index)
		if (clients[index] == INVALID_SOCKET || connect(clients[index], (SOCKADDR *)&address, size)) return 89;
	int length = sizeof(local), peer_length = sizeof(peer);
	SOCKET server = WSAAccept(listener, (SOCKADDR *)&peer, &peer_length, NULL, 0);
	if (server == INVALID_SOCKET || getsockname(clients[0], (SOCKADDR *)&local, &length) || peer_length != sizeof(peer) ||
		peer.sin_family != AF_INET || peer.sin_port != local.sin_port) return 90;
	closesocket(server);
	server = WSAAccept(listener, NULL, NULL, take_or_refuse, 1);
	if (server == INVALID_SOCKET || data_seen != 1) return 91;
	length = sizeof(local);
	if (getsockname(clients[1], (SOCKADDR *)&local, &length) || caller_seen.sin_family != AF_INET || caller_seen.sin_port != local.sin_port ||
		callee_seen.sin_family != AF_INET || callee_seen.sin_port != address.sin_port) return 92;
	closesocket(server);
	if (WSAAccept(listener, NULL, NULL, take_or_refuse, 2) != INVALID_SOCKET || WSAGetLastError() != WSAECONNREFUSED || data_seen != 2) return 93;
	/* The refused connection is closed: its client reads the end of the stream or a reset, never waits. */
	char byte;
	const int read = recv(clients[2], &byte, 1, 0);
	if (read != 0 && !(read == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET)) return 94;
	for (int index = 0; index < 3; ++index) closesocket(clients[index]);
	closesocket(listener);
	return 0;
}

/* A server that closed its connections first leaves their port in TIME_WAIT; started again at once, it binds and listens on the same
 * port, as the EA app's LSX server does. A port somebody listens on stays refused, and SO_REUSEADDR reads as the program set it. */
static int listen_again(void)
{
	SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	SOCKADDR_IN address;
	zero(&address, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int size = sizeof(address);
	if (listener == INVALID_SOCKET || client == INVALID_SOCKET || bind(listener, (SOCKADDR *)&address, size) ||
		getsockname(listener, (SOCKADDR *)&address, &size) || listen(listener, 2) || connect(client, (SOCKADDR *)&address, size)) return 95;
	SOCKET server = accept(listener, NULL, NULL);
	char byte;
	if (server == INVALID_SOCKET || closesocket(server) || recv(client, &byte, 1, 0) != 0) return 96;
	closesocket(client);
	closesocket(listener);
	SOCKET again = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), third = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (again == INVALID_SOCKET || third == INVALID_SOCKET || bind(again, (SOCKADDR *)&address, size) || listen(again, 2)) return 97;
	if (bind(third, (SOCKADDR *)&address, size) != SOCKET_ERROR || WSAGetLastError() != WSAEADDRINUSE) return 98;
	int reuse = -1, length = sizeof(reuse);
	if (getsockopt(third, SOL_SOCKET, SO_REUSEADDR, (char *)&reuse, &length) || reuse || length != sizeof(reuse)) return 99;
	reuse = 1;
	if (setsockopt(third, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof(reuse))) return 95;
	reuse = 0;
	if (getsockopt(third, SOL_SOCKET, SO_REUSEADDR, (char *)&reuse, &length) || reuse != 1) return 99;
	closesocket(third);
	closesocket(again);
	return 0;
}

int raven_entry(void)
{
	WSADATA data;
	if (WSAStartup(MAKEWORD(2, 2), &data)) return 1;
	int result = datagrams(AF_INET);
	if (result) return result;
	result = datagrams(AF_INET6);
	if (result) return result + 100;
	result = selected_events();
	if (result) return result;
	result = nonblocking_accept();
	if (result) return result;
	result = inherited_close();
	if (result) return result;
	result = selected_batch();
	if (result) return result;
	result = accepted_with_data();
	if (result) return result;
	result = address_text();
	if (result) return result;
	result = conditional_accept();
	if (result) return result;
	result = listen_again();
	if (result) return result;
	WSACleanup();
	return 0;
}
