/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "ftp.h"

/* The two connections of FTP: the one for commands and their answers, and the one each file or listing comes on. */

static DWORD socket_error(void)
{
	const int error = WSAGetLastError();
	return error == WSAETIMEDOUT ? ERROR_INTERNET_TIMEOUT : error == WSAECONNRESET ? ERROR_INTERNET_CONNECTION_RESET : ERROR_INTERNET_CONNECTION_ABORTED;
}

static void set_timeouts(SOCKET socket, const struct handle *handle)
{
	setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&handle->receive_timeout, sizeof handle->receive_timeout);
	setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, (const char *)&handle->send_timeout, sizeof handle->send_timeout);
}

/* Waits for a socket to be ready: to be written to, or for a connection to come. */
static BOOL wait_socket(SOCKET socket, DWORD timeout, BOOL writing)
{
	struct timeval time = {(long)(timeout / 1000), (long)(timeout % 1000) * 1000};
	fd_set ready, failed;
	FD_ZERO(&ready);
	FD_ZERO(&failed);
	FD_SET(socket, &ready);
	FD_SET(socket, &failed);
	return select(0, writing ? NULL : &ready, writing ? &ready : NULL, &failed, timeout ? &time : NULL) > 0 && !FD_ISSET(socket, &failed);
}

static SOCKET reach(const struct sockaddr *address, int length, const struct handle *handle)
{
	SOCKET made = socket(address->sa_family, SOCK_STREAM, IPPROTO_TCP);
	u_long nonblocking = 1;
	if (made == INVALID_SOCKET)
		return made;
	ioctlsocket(made, FIONBIO, &nonblocking);
	if (connect(made, address, length) && (WSAGetLastError() != WSAEWOULDBLOCK || !wait_socket(made, handle->connect_timeout, TRUE))) {
		closesocket(made);
		return INVALID_SOCKET;
	}
	nonblocking = 0;
	ioctlsocket(made, FIONBIO, &nonblocking);
	set_timeouts(made, handle);
	return made;
}

static DWORD send_all(SOCKET socket, const char *data, DWORD size, DWORD *sent)
{
	while (*sent < size) {
		const int part = send(socket, data + *sent, (int)(size - *sent), 0);
		if (part <= 0)
			return socket_error();
		*sent += part;
	}
	return 0;
}

/* ---- commands ---- */

/* Adds one more line of the server to a text, without the end of the line. */
static DWORD read_line(struct handle *connection, struct bytes *line)
{
	struct ftp *const ftp = connection->ftp;
	for (;;) {
		char part[512];
		int got;
		for (SIZE_T index = 0; index < ftp->received.length; ++index)
			if (ftp->received.data[ftp->received.start + index] == '\n') {
				const BOOL added = add_bytes(line, ftp->received.data + ftp->received.start, index + 1);
				ftp->received.start += index + 1;
				ftp->received.length -= index + 1;
				return added ? 0 : ERROR_NOT_ENOUGH_MEMORY;
			}
		/* No answer has lines like this; what sends them is not an FTP server. */
		if (ftp->received.length > 65536)
			return ERROR_INTERNET_EXTENDED_ERROR;
		got = recv(ftp->control, part, sizeof part, 0);
		if (got <= 0)
			return got ? socket_error() : ERROR_INTERNET_CONNECTION_ABORTED;
		if (!add_bytes(&ftp->received, part, got))
			return ERROR_NOT_ENOUGH_MEMORY;
	}
}

static BOOL is_digit(BYTE character) { return character >= '0' && character <= '9'; }
