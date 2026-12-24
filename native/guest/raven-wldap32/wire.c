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
