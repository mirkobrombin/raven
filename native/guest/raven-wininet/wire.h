/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The way to an HTTP server: winhttp.dll, whose header does not go together with wininet.h. Functions answer an error code, whose numbers
 * the two libraries share, or zero. */
#ifndef RAVEN_WININET_WIRE_H
#define RAVEN_WININET_WIRE_H

#include <windows.h>

struct wire_request {
	const WCHAR *host, *verb, *path, *headers;
	WORD port;
	BOOL secure, decode;
	DWORD security, connect_timeout, send_timeout, receive_timeout;
	const WCHAR *proxy;
	const void *body;
	DWORD size;
};

void *open_line(const WCHAR *agent);
void close_line(void *line);
DWORD send_wire(void *line, const struct wire_request *request, void *volatile *wire);
/* Waits for the answer and hands out its first line and headers, to be freed by the caller. */
DWORD answer_wire(void *wire, WCHAR **head);
DWORD wire_available(void *wire, DWORD *size);
DWORD read_wire(void *wire, void *buffer, DWORD size, DWORD *got);
/* Ends what another thread waits for on a request, which fails there; the request itself stays for that thread to close. */
void abort_wire(void *wire);
void close_wire(void *wire);

#endif
