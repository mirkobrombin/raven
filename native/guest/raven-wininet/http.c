/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

/* HTTP requests: the exchange with the server, with the cookies, credentials and redirects that WinINet sees to itself. */

#define REPLACE (HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE)

BOOL request_url(struct handle *request, struct text *url)
{
	const BOOL secure = (request->flags & INTERNET_FLAG_SECURE) != 0;
	add_text(url, secure ? L"https://" : L"http://");
	add_text(url, request->host);
	if (request->port != (secure ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT)) {
		add_text(url, L":");
		add_number(url, request->port);
	}
	return add_text(url, request->path);
}

/* Closes the way to the server and what the answer was kept in. */
void end_request(struct handle *request)
{
	void *wire;
	EnterCriticalSection(&request->lock);
	wire = request->wire;
	request->wire = NULL;
	LeaveCriticalSection(&request->lock);
	close_wire(wire);
	if (request->file != INVALID_HANDLE_VALUE)
		CloseHandle(request->file);
	if (request->source != INVALID_HANDLE_VALUE)
		CloseHandle(request->source);
	request->file = request->source = INVALID_HANDLE_VALUE;
}

static BOOL path_part(const WCHAR *path, WCHAR *out, DWORD room)
{
	DWORD length = 0;
	while (path[length] && path[length] != L'?' && length + 1 < room) {
		out[length] = path[length];
		++length;
	}
	out[length] = 0;
	return TRUE;
}
