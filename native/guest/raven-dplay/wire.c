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
