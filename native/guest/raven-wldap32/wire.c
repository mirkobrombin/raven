/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the network under a connection. */
#include "directory.h"
#include <mstcpip.h>

enum { USUAL_WAIT = 30000, PIECE = 16384 };

/* ---- piles of bytes ---- */

BOOL add_bytes(pile *to, const void *bytes, DWORD size)
{
	if (size > to->room - to->size) {
		const DWORD room = max(to->size + size, to->room * 2 + PIECE);
		BYTE *const grown = make_room(room);
		if (!grown)
			return FALSE;
		memcpy(grown, to->bytes, to->size);
		give_back(to->bytes);
		to->bytes = grown;
		to->room = room;
	}
	memcpy(to->bytes + to->size, bytes, size);
	to->size += size;
	return TRUE;
}

void drop_bytes(pile *from, DWORD size)
{
	from->size -= size;
	memmove(from->bytes, from->bytes + size, from->size);
}

/* ---- opening ---- */

static BOOL wait_socket(SOCKET socket, BOOL to_write, DWORD wait)
{
	const struct timeval time = {(long)(wait / 1000), (long)(wait % 1000 * 1000)};
	fd_set one, failed;
	FD_ZERO(&one);
	FD_ZERO(&failed);
	FD_SET(socket, &one);
	FD_SET(socket, &failed);
	return select(0, to_write ? NULL : &one, to_write ? &one : NULL, &failed, wait == INFINITE ? NULL : &time) > 0;
}

static SOCKET connect_to(const ADDRINFOA *place, DWORD wait)
{
	const SOCKET made = socket(place->ai_family, place->ai_socktype, place->ai_protocol);
	u_long waits_not = 1, waits = 0;
	int error = 0, size = sizeof error;
	if (made == INVALID_SOCKET)
		return made;
	ioctlsocket(made, FIONBIO, &waits_not);
	if (connect(made, place->ai_addr, (int)place->ai_addrlen) && (WSAGetLastError() != WSAEWOULDBLOCK || !wait_socket(made, TRUE, wait) ||
		getsockopt(made, SOL_SOCKET, SO_ERROR, (char *)&error, &size) || error)) {
		closesocket(made);
		return INVALID_SOCKET;
	}
	ioctlsocket(made, FIONBIO, &waits);
	return made;
}

/* The next of the hosts "name name:port [address]:port", cut in place. */
static char *next_host(char **list, const char **port)
{
	char *name, *at = *list;
	*port = NULL;
	while (*at == ' ')
		++at;
	if (!*(name = at))
		return NULL;
	while (*at && *at != ' ')
		++at;
	if (*at)
		*at++ = 0;
	*list = at;
	at = name;
	if (*name == '[') {
		++name;
		while (*at && *at != ']')
			++at;
		if (*at)
			*at++ = 0;
	} else {
		const char *more;
		while (*at && *at != ':')
			++at;
		/* An address of IPv6 without brackets has no port. */
		for (more = *at ? at + 1 : at; *more; ++more)
			if (*more == ':')
				return name;
	}
	if (*at == ':') {
		*at = 0;
		*port = at + 1;
	}
	return name;
}

static ULONG open_one(connection *self, const char *name, const char *port, DWORD wait)
{
	ADDRINFOA wanted = {.ai_family = AF_UNSPEC, .ai_socktype = self->datagrams ? SOCK_DGRAM : SOCK_STREAM,
		.ai_protocol = self->datagrams ? IPPROTO_UDP : IPPROTO_TCP}, *places, *one;
	char number[12];
	SOCKET made = INVALID_SOCKET;
	if (!port)
		wsprintfA(number, "%u", self->port ? self->port : self->secure ? LDAP_SSL_PORT : LDAP_PORT);
	if (getaddrinfo(name, port ? port : number, &wanted, &places))
		return LDAP_SERVER_DOWN;
	for (one = places; one && made == INVALID_SOCKET; one = one->ai_next)
		made = connect_to(one, wait);
	freeaddrinfo(places);
	if (made == INVALID_SOCKET)
		return LDAP_SERVER_DOWN;
	self->socket = made;
	return LDAP_SUCCESS;
}

ULONG open_wire(connection *self, DWORD wait)
{
	char *const hosts = copy_bytes(self->hosts, lstrlenA(self->hosts));
	char *rest = hosts, *name;
	const char *port;
	ULONG status = hosts ? LDAP_SERVER_DOWN : LDAP_NO_MEMORY;
	const BOOL yes = TRUE;
	if (!wait || wait == INFINITE)
		wait = USUAL_WAIT;
	while (hosts && status && (name = next_host(&rest, &port)))
		if (!(status = open_one(self, name, port, wait))) {
			give_back(self->host);
			self->host = copy_bytes(name, lstrlenA(name));
			setsockopt(self->socket, IPPROTO_TCP, TCP_NODELAY, (const char *)&yes, sizeof yes);
			if (self->keeps_alive)
				setsockopt(self->socket, SOL_SOCKET, SO_KEEPALIVE, (const char *)&yes, sizeof yes);
			if (self->send_wait)
				setsockopt(self->socket, SOL_SOCKET, SO_SNDTIMEO, (const char *)&self->send_wait, sizeof self->send_wait);
			self->lost = FALSE;
			self->connected = TRUE;
			self->public.ld_sb.sb_sd = self->socket;
			self->public.ld_sb.sb_naddr = self->datagrams;
			self->public.ld_host = self->host;
			if (self->secure && (status = start_tls(self, wait)))
				close_wire(self);
		}
	give_back(hosts);
	return status;
}

void close_wire(connection *self)
{
	end_security(&self->signature);
	end_security(&self->tls);
	if (self->socket != INVALID_SOCKET) {
		shutdown(self->socket, SD_SEND);
		closesocket(self->socket);
	}
	self->socket = INVALID_SOCKET;
	self->public.ld_sb.sb_sd = INVALID_SOCKET;
	self->connected = self->bound = FALSE;
	self->raw.size = self->plain.size = 0;
}

/* ---- bytes ---- */

ULONG send_all(connection *self, const void *bytes, DWORD size)
{
	const char *at = bytes;
	while (size) {
		const int sent = send(self->socket, at, (int)min(size, 0x100000), 0);
		if (sent <= 0)
			return WSAGetLastError() == WSAETIMEDOUT ? LDAP_TIMEOUT : LDAP_SERVER_DOWN;
		at += sent;
		size -= sent;
	}
	return LDAP_SUCCESS;
}

ULONG send_bytes(connection *self, const BYTE *bytes, DWORD size)
{
	return self->signature.works ? protect(self, &self->signature, bytes, size) :
		self->tls.works ? protect(self, &self->tls, bytes, size) : send_all(self, bytes, size);
}

ULONG receive_some(connection *self, pile *into, DWORD wait)
{
	BYTE piece[PIECE];
	int size;
	if (!wait_socket(self->socket, FALSE, wait))
		return LDAP_TIMEOUT;
	if ((size = recv(self->socket, (char *)piece, sizeof piece, 0)) <= 0)
		return LDAP_SERVER_DOWN;
	return add_bytes(into, piece, size) ? LDAP_SUCCESS : LDAP_NO_MEMORY;
}

ULONG read_bytes(connection *self, DWORD wait)
{
	pile *const from = self->tls.works || self->signature.works ? &self->raw : &self->plain;
	ULONG status = receive_some(self, from, wait);
	if (status)
		return status;
	if (self->signature.works)
		return unprotect(self, &self->signature, &self->raw, &self->plain);
	return self->tls.works ? unprotect(self, &self->tls, &self->raw, &self->plain) : LDAP_SUCCESS;
}
