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

/* Sends the request once and waits for the first line and headers of the answer. */
static DWORD exchange(struct handle *request, const WCHAR *extra, const void *body, DWORD size, WCHAR **head)
{
	const BOOL secure = (request->flags & INTERNET_FLAG_SECURE) != 0;
	struct wire_request wire = {0};
	struct text lines = {0};
	WCHAR path[INTERNET_MAX_PATH_LENGTH], *cookies = NULL, *proxy;
	BOOL cookie_sent = FALSE;
	DWORD error;
	path_part(request->path, path, ARRAYSIZE(path));
	if (!(request->flags & INTERNET_FLAG_NO_COOKIES))
		cookies = cookies_for(request->host, path, secure, TRUE, NULL);
	for (DWORD index = 0; index < request->sent.count; ++index) {
		const struct header *header = &request->sent.list[index];
		/* The length is that of the body as it is sent. */
		if (!lstrcmpiW(header->name, L"Content-Length") || !lstrcmpiW(header->name, L"Transfer-Encoding"))
			continue;
		add_text(&lines, header->name);
		add_text(&lines, L": ");
		add_text(&lines, header->value);
		if (cookies && !cookie_sent && !lstrcmpiW(header->name, L"Cookie")) {
			add_text(&lines, L"; ");
			add_text(&lines, cookies);
			cookie_sent = TRUE;
		}
		add_text(&lines, L"\r\n");
	}
	if (cookies && !cookie_sent) {
		add_text(&lines, L"Cookie: ");
		add_text(&lines, cookies);
		add_text(&lines, L"\r\n");
	}
	add_text(&lines, extra);
	give_back(cookies);
	proxy = proxy_for(request);
	wire.host = request->host;
	wire.port = request->port;
	wire.verb = request->verb;
	wire.path = request->path;
	wire.headers = lines.data ? lines.data : L"";
	wire.secure = secure;
	wire.decode = request->decode;
	wire.security = request->security;
	wire.connect_timeout = request->connect_timeout;
	wire.send_timeout = request->send_timeout;
	wire.receive_timeout = request->receive_timeout;
	wire.proxy = proxy;
	wire.body = body;
	wire.size = size;
	announce(request, request->parent);
	notify(request, INTERNET_STATUS_SENDING_REQUEST, NULL, 0);
	error = request->closed ? ERROR_INTERNET_OPERATION_CANCELLED : send_wire(session_of(request)->line, &wire, &request->wire);
	give_back(lines.data);
	give_back(proxy);
	if (!error) {
		DWORD sent = (DWORD)lines.length + size, received;
		notify(request, INTERNET_STATUS_REQUEST_SENT, &sent, sizeof sent);
		notify(request, INTERNET_STATUS_RECEIVING_RESPONSE, NULL, 0);
		error = answer_wire(request->wire, head);
		received = error ? 0 : lstrlenW(*head);
		if (!error)
			notify(request, INTERNET_STATUS_RESPONSE_RECEIVED, &received, sizeof received);
	}
	return request->closed ? ERROR_INTERNET_OPERATION_CANCELLED : error;
}

/* Takes the answer's first line and headers apart. */
static BOOL read_head(struct handle *request, const WCHAR *head)
{
	const WCHAR *space = find_character(head, L' '), *end = head;
	while (*end && *end != L'\r' && *end != L'\n')
		++end;
	clear_headers(&request->answered);
	give_back(request->version);
	give_back(request->status_text);
	request->version = copy_part(head, space && space < end ? space - head : end - head);
	request->status = space && space < end ? (DWORD)read_number(space + 1) : 0;
	space = space && space < end ? find_character(space + 1, L' ') : NULL;
	request->status_text = space && space < end ? copy_part(space + 1, end - space - 1) : copy_text(L"");
	while (*end == L'\r' || *end == L'\n')
		++end;
	put_lines(&request->answered, end, lstrlenW(end), HTTP_ADDREQ_FLAG_ADD);
	return request->status != 0;
}

static void keep_cookies(struct handle *request)
{
	WCHAR path[INTERNET_MAX_PATH_LENGTH];
	const WCHAR *line;
	if (request->flags & INTERNET_FLAG_NO_COOKIES)
		return;
	path_part(request->path, path, ARRAYSIZE(path));
	for (DWORD index = 0; (line = find_header(&request->answered, L"Set-Cookie", index)); ++index)
		keep_cookie(request->host, path, line, INTERNET_COOKIE_HTTPONLY);
}
