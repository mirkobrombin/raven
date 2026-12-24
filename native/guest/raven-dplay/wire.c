/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: the TCP/IP service provider. Every machine listens on one port for streams and datagrams; what it sends goes out
 * on streams of its own, and what it hears comes in on those of the others. */
#include "dplay_session.h"

enum { READ_AT_ONCE = 0x4000, KEEP_IDLE = 10000, SEND_REST = 3000 };

typedef struct stream {
	struct stream *next;
	SOCKET socket;
	/* The machine at the other end; the port of one that came in is known once it said where it listens. */
	SOCKADDR_IN peer;
	BOOL ours, connecting, probed, dead;
	BYTE *in, *out;
	DWORD have, in_room, left, out_room, used;
} stream;

struct wire {
	SOCKET listener, datagram, hosts;
	WORD ports[2];
	HANDLE wakes, thread;
	BOOL ends;
	DWORD ends_by;
	stream *streams;
};

/* ---- ports ---- */

static SOCKET bound(wire *self, int type, WORD port, BOOL shared)
{
	const SOCKADDR_IN place = {AF_INET, htons(port)};
	const SOCKET made = socket(AF_INET, type, 0);
	const BOOL yes = TRUE;
	if (made == INVALID_SOCKET)
		return made;
	setsockopt(made, SOL_SOCKET, shared ? SO_REUSEADDR : SO_EXCLUSIVEADDRUSE, (const char *)&yes, sizeof yes);
	if (type == SOCK_DGRAM)
		setsockopt(made, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof yes);
	if (bind(made, (const SOCKADDR *)&place, sizeof place) || (type == SOCK_STREAM && listen(made, SOMAXCONN)) ||
		WSAEventSelect(made, self->wakes, FD_READ | FD_WRITE | FD_ACCEPT | FD_CONNECT | FD_CLOSE)) {
		closesocket(made);
		return INVALID_SOCKET;
	}
	return made;
}

static void end_socket(SOCKET *self)
{
	if (*self != INVALID_SOCKET)
		closesocket(*self);
	*self = INVALID_SOCKET;
}

static BOOL take_ports(wire *self, WORD wanted)
{
	const WORD first = wanted ? wanted : FIRST_PORT, last = wanted ? wanted : LAST_PORT;
	WORD port;
	for (port = first; port >= first && port <= last; ++port) {
		self->listener = bound(self, SOCK_STREAM, port, FALSE);
		if (self->listener == INVALID_SOCKET)
			continue;
		self->datagram = bound(self, SOCK_DGRAM, port, FALSE);
		if (self->datagram != INVALID_SOCKET) {
			self->ports[0] = self->ports[1] = port;
			return TRUE;
		}
		end_socket(&self->listener);
	}
	return FALSE;
}

void own_places(session *self, SOCKADDR_IN places[2])
{
	int index;
	memset(places, 0, 2 * sizeof *places);
	for (index = 0; index < 2; ++index) {
		places[index].sin_family = AF_INET;
		places[index].sin_port = self->net ? htons(self->net->ports[index]) : 0;
	}
}

HRESULT listen_as_host(session *self)
{
	wire *const net = self->net;
	if (net && net->hosts == INVALID_SOCKET)
		net->hosts = bound(net, SOCK_DGRAM, PORT_OF_HOSTS, TRUE);
	return net && net->hosts != INVALID_SOCKET ? DP_OK : DPERR_CANNOTCREATESERVER;
}

void end_as_host(session *self)
{
	if (self->net)
		end_socket(&self->net->hosts);
}

HRESULT resolve(const WCHAR *name, SOCKADDR_IN *out)
{
	char text[256];
	const struct hostent *found;
	if (!WideCharToMultiByte(CP_ACP, 0, name, -1, text, sizeof text, NULL, NULL))
		return DPERR_INVALIDPARAMS;
	out->sin_family = AF_INET;
	out->sin_addr.s_addr = inet_addr(text);
	if (out->sin_addr.s_addr != INADDR_NONE)
		return DP_OK;
	if (!(found = gethostbyname(text)) || found->h_addrtype != AF_INET || !found->h_addr_list[0])
		return DPERR_NOCONNECTION;
	memcpy(&out->sin_addr, found->h_addr_list[0], sizeof out->sin_addr);
	return DP_OK;
}

/* ---- streams ---- */

static BOOL reserve(BYTE **bytes, DWORD *room, DWORD used, DWORD wanted)
{
	const DWORD larger = max(wanted, 2 * *room);
	BYTE *made;
	if (wanted <= *room)
		return TRUE;
	if (!(made = make_room(larger)))
		return FALSE;
	if (used)
		memcpy(made, *bytes, used);
	give_back(*bytes);
	*bytes = made;
	*room = larger;
	return TRUE;
}

static stream *add_stream(wire *self, SOCKET socket, const SOCKADDR_IN *peer, BOOL ours)
{
	stream *const made = make_room(sizeof *made);
	const BOOL yes = TRUE;
	if (!made) {
		closesocket(socket);
		return NULL;
	}
	/* The messages of games are small and must not wait for more. */
	setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, (const char *)&yes, sizeof yes);
	made->socket = socket;
	made->peer = *peer;
	made->ours = ours;
	made->used = GetTickCount();
	made->next = self->streams;
	self->streams = made;
	return made;
}

/* Starts to connect, which goes on while the thread waits. */
static SOCKET call_place(wire *self, const SOCKADDR_IN *to)
{
	const SOCKET made = socket(AF_INET, SOCK_STREAM, 0);
	if (made == INVALID_SOCKET)
		return made;
	if (WSAEventSelect(made, self->wakes, FD_READ | FD_WRITE | FD_CONNECT | FD_CLOSE) ||
		(connect(made, (const SOCKADDR *)to, sizeof *to) && WSAGetLastError() != WSAEWOULDBLOCK)) {
		closesocket(made);
		return INVALID_SOCKET;
	}
	return made;
}

static stream *stream_to(wire *self, const SOCKADDR_IN *to)
{
	stream *one;
	SOCKET made;
	for (one = self->streams; one; one = one->next)
		if (one->ours && !one->dead && one->peer.sin_addr.s_addr == to->sin_addr.s_addr && one->peer.sin_port == to->sin_port)
			return one;
	if ((made = call_place(self, to)) == INVALID_SOCKET || !(one = add_stream(self, made, to, TRUE)))
		return NULL;
	one->connecting = TRUE;
	return one;
}

static void flush(stream *self)
{
	DWORD gone = 0;
	while (!self->connecting && gone < self->left) {
		const int count = send(self->socket, (const char *)self->out + gone, self->left - gone, 0);
		if (count <= 0)
			break;
		gone += count;
	}
	if (gone)
		memmove(self->out, self->out + gone, self->left -= gone);
}

HRESULT send_bytes(session *self, const SOCKADDR_IN *to, BYTE *bytes, DWORD size, BOOL surely)
{
	wire *const net = self->net;
	const DWORD marked = size | 0xfabU << 20;
	SOCKADDR_IN from = {AF_INET}, near_by = *to;
	stream *way;
	if (!net)
		return DPERR_NOCONNECTION;
	from.sin_port = htons(net->ports[0]);
	memcpy(bytes, &marked, sizeof marked);
	memcpy(bytes + sizeof marked, &from, sizeof from);
	if (!surely) {
		const int sent = sendto(net->datagram, (const char *)bytes, size, 0, (const SOCKADDR *)to, sizeof *to);
		if (sent != SOCKET_ERROR || WSAGetLastError() == WSAEWOULDBLOCK || to->sin_addr.s_addr != INADDR_BROADCAST)
			return DP_OK;
		/* Without a network there is still this machine. */
		near_by.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		sendto(net->datagram, (const char *)bytes, size, 0, (const SOCKADDR *)&near_by, sizeof near_by);
		return DP_OK;
	}
	if (!(way = stream_to(net, to)))
		return DPERR_NOCONNECTION;
	if (!reserve(&way->out, &way->out_room, way->left, way->left + size))
		return DPERR_OUTOFMEMORY;
	memcpy(way->out + way->left, bytes, size);
	way->left += size;
	way->used = GetTickCount();
	flush(way);
	return DP_OK;
}

/* ---- the thread ---- */

static void take_streams(wire *self)
{
	SOCKADDR_IN peer;
	int size = sizeof peer;
	SOCKET made;
	while ((made = accept(self->listener, (SOCKADDR *)&peer, &size)) != INVALID_SOCKET) {
		peer.sin_port = 0;
		if (WSAEventSelect(made, self->wakes, FD_READ | FD_WRITE | FD_CLOSE))
			closesocket(made);
		else
			add_stream(self, made, &peer, FALSE);
		size = sizeof peer;
	}
}

/* Hears a message; the head says where its machine listens. */
static void hear_bytes(session *self, const BYTE *bytes, DWORD size, SOCKADDR_IN from)
{
	SOCKADDR_IN head;
	memcpy(&head, bytes + sizeof(DWORD), sizeof head);
	from.sin_family = AF_INET;
	from.sin_port = head.sin_port;
	memset(from.sin_zero, 0, sizeof from.sin_zero);
	hear(self, bytes + HEAD, size - HEAD, &from);
}

static void read_datagrams(session *self, SOCKET from, BYTE *bytes)
{
	SOCKADDR_IN peer;
	int size = sizeof peer, count;
	while (from != INVALID_SOCKET && ((count = recvfrom(from, (char *)bytes, 0x10000, 0, (SOCKADDR *)&peer, &size)) >= 0 ||
		WSAGetLastError() == WSAECONNRESET)) {
		if (count > HEAD)
			hear_bytes(self, bytes, count, peer);
		size = sizeof peer;
	}
}

static void read_stream(session *self, stream *one)
{
	DWORD at = 0, size;
	int count;
	for (;;) {
		if (!reserve(&one->in, &one->in_room, one->have, one->have + READ_AT_ONCE)) {
			one->dead = TRUE;
			return;
		}
		count = recv(one->socket, (char *)one->in + one->have, READ_AT_ONCE, 0);
		if (count <= 0) {
			one->dead = !count || WSAGetLastError() != WSAEWOULDBLOCK;
			break;
		}
		one->have += count;
		for (at = 0; one->have - at >= sizeof(DWORD); at += size) {
			memcpy(&size, one->in + at, sizeof size);
			size &= LARGEST_MESSAGE;
			if (size < HEAD) {
				one->dead = TRUE;
				return;
			}
			if (one->have - at < size)
				break;
			memcpy(&one->peer.sin_port, one->in + at + sizeof(DWORD) + FIELD_OFFSET(SOCKADDR_IN, sin_port), sizeof one->peer.sin_port);
			hear_bytes(self, one->in + at, size, one->peer);
		}
		memmove(one->in, one->in + at, one->have -= at);
	}
}

/* A stream that ended may mean that its machine is gone, which another call finds out. */
static void end_stream(session *self, stream *one)
{
	wire *const net = self->net;
	closesocket(one->socket);
	one->socket = INVALID_SOCKET;
	if (net->ends)
		return;
	if (one->ours && !one->connecting && !one->probed && !one->left && machine_at(self, &one->peer)) {
		one->probed = one->connecting = TRUE;
		one->have = 0;
		if ((one->socket = call_place(net, &one->peer)) != INVALID_SOCKET)
			one->dead = FALSE;
	}
	if (one->ours && one->dead && (one->connecting || one->left))
		lose_place(self, &one->peer);
	else if (!one->ours && one->peer.sin_port && machine_at(self, &one->peer))
		stream_to(net, &one->peer);
}

static void tend_streams(session *self)
{
	wire *const net = self->net;
	const DWORD now = GetTickCount();
	stream *one, **link;
	for (one = net->streams; one; one = one->next) {
		if (one->dead)
			continue;
		if (one->connecting) {
			WSANETWORKEVENTS came = {0};
			WSAEnumNetworkEvents(one->socket, NULL, &came);
			if (!(came.lNetworkEvents & FD_CONNECT))
				continue;
			if (came.iErrorCode[FD_CONNECT_BIT]) {
				one->dead = TRUE;
				continue;
			}
			one->connecting = FALSE;
		}
		flush(one);
		read_stream(self, one);
		if (one->ours && !one->left && now - one->used > KEEP_IDLE && !machine_at(self, &one->peer)) {
			shutdown(one->socket, SD_SEND);
			closesocket(one->socket);
			one->socket = INVALID_SOCKET;
			one->dead = TRUE;
		}
	}
	for (one = net->streams; one; one = one->next)
		if (one->dead && one->socket != INVALID_SOCKET)
			end_stream(self, one);
	for (link = &net->streams; *link;)
		if ((one = *link)->dead) {
			*link = one->next;
			give_back(one->in);
			give_back(one->out);
			give_back(one);
		} else
			link = &one->next;
}

/* Whether everything that was sent before the end is on its way. */
static BOOL all_gone(const wire *self)
{
	const stream *one;
	for (one = self->streams; one; one = one->next)
		if (one->left && !one->dead)
			return FALSE;
	return TRUE;
}

static DWORD WINAPI wire_thread(void *context)
{
	session *const self = context;
	wire *const net = self->net;
	BYTE *const bytes = make_room(0x10000);
	BOOL ends = !bytes;
	DWORD left;
	while (!ends) {
		EnterCriticalSection(&self->lock);
		if (!net->ends) {
			take_streams(net);
			read_datagrams(self, net->datagram, bytes);
			read_datagrams(self, net->hosts, bytes);
		}
		tend_streams(self);
		left = net->ends ? 20 : keep_time(self);
		/* The streams to machines that only asked are ended after a while. */
		if (net->streams)
			left = min(left, KEEP_IDLE);
		ends = net->ends && (all_gone(net) || (LONG)(GetTickCount() - net->ends_by) >= 0);
		LeaveCriticalSection(&self->lock);
		if (!ends)
			WaitForSingleObject(net->wakes, left);
	}
	give_back(bytes);
	return 0;
}

void wake_wire(session *self)
{
	if (self->net)
		SetEvent(self->net->wakes);
}

HRESULT start_wire(session *self)
{
	HRESULT status = DP_OK;
	WSADATA about;
	wire *made;
	EnterCriticalSection(&self->lock);
	if (!self->net) {
		if (!(made = make_room(sizeof *made)))
			status = DPERR_OUTOFMEMORY;
		else if (WSAStartup(MAKEWORD(2, 2), &about)) {
			give_back(made);
			status = DPERR_UNAVAILABLE;
		} else {
			made->listener = made->datagram = made->hosts = INVALID_SOCKET;
			made->wakes = CreateEventW(NULL, FALSE, FALSE, NULL);
			self->net = made;
			if (!take_ports(made, self->port) || !(made->thread = CreateThread(NULL, 0, wire_thread, self, 0, NULL))) {
				self->net = NULL;
				end_socket(&made->listener);
				end_socket(&made->datagram);
				CloseHandle(made->wakes);
				give_back(made);
				WSACleanup();
				status = DPERR_NOCONNECTION;
			}
		}
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

void stop_wire(session *self)
{
	wire *const net = self->net;
	if (!net)
		return;
	EnterCriticalSection(&self->lock);
	net->ends = TRUE;
	net->ends_by = GetTickCount() + SEND_REST;
	LeaveCriticalSection(&self->lock);
	SetEvent(net->wakes);
	WaitForSingleObject(net->thread, INFINITE);
	CloseHandle(net->thread);
	EnterCriticalSection(&self->lock);
	self->net = NULL;
	LeaveCriticalSection(&self->lock);
	while (net->streams) {
		stream *const one = net->streams;
		net->streams = one->next;
		if (one->socket != INVALID_SOCKET) {
			shutdown(one->socket, SD_SEND);
			closesocket(one->socket);
		}
		give_back(one->in);
		give_back(one->out);
		give_back(one);
	}
	end_socket(&net->listener);
	end_socket(&net->datagram);
	end_socket(&net->hosts);
	CloseHandle(net->wakes);
	give_back(net);
	WSACleanup();
}
