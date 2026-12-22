/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <windows.h>
#include <winhttp.h>
#include "wire.h"

/* Not in every version of the header. */
#define OPTION_DECOMPRESSION 118

/* A request and the connection it was made on, which closes with it. */
struct wire {
	HINTERNET connection, request;
};

void *open_line(const WCHAR *agent)
{
	return WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
}

void close_line(void *line)
{
	if (line)
		WinHttpCloseHandle(line);
}

void abort_wire(void *opened)
{
	struct wire *wire = opened;
	const HINTERNET request = InterlockedExchangePointer(&wire->request, NULL);
	if (request)
		WinHttpCloseHandle(request);
}

void close_wire(void *opened)
{
	struct wire *wire = opened;
	if (!wire)
		return;
	abort_wire(wire);
	if (wire->connection)
		WinHttpCloseHandle(wire->connection);
	HeapFree(GetProcessHeap(), 0, wire);
}

static void set_number(HINTERNET handle, DWORD option, DWORD value)
{
	WinHttpSetOption(handle, option, &value, sizeof value);
}

DWORD send_wire(void *line, const struct wire_request *request, void *volatile *out)
{
	struct wire *wire = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *wire);
	DWORD error;
	if (!wire)
		return ERROR_NOT_ENOUGH_MEMORY;
	wire->connection = WinHttpConnect(line, request->host, request->port, 0);
	if (wire->connection)
		wire->request = WinHttpOpenRequest(wire->connection, request->verb, request->path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
			request->secure ? WINHTTP_FLAG_SECURE : 0);
	if (!wire->request) {
		error = GetLastError();
		close_wire(wire);
		return error;
	}
	/* Redirects, cookies and credentials are WinINet's own. */
	set_number(wire->request, WINHTTP_OPTION_REDIRECT_POLICY, WINHTTP_OPTION_REDIRECT_POLICY_NEVER);
	if (request->security)
		set_number(wire->request, WINHTTP_OPTION_SECURITY_FLAGS, request->security);
	if (request->decode)
		set_number(wire->request, OPTION_DECOMPRESSION, 3);
	if (request->proxy) {
		WINHTTP_PROXY_INFO proxy = {WINHTTP_ACCESS_TYPE_NAMED_PROXY, (WCHAR *)request->proxy, NULL};
		WinHttpSetOption(wire->request, WINHTTP_OPTION_PROXY, &proxy, sizeof proxy);
	}
	WinHttpSetTimeouts(wire->request, 0, (int)request->connect_timeout, (int)request->send_timeout, (int)request->receive_timeout);
	/* Published before it is sent, for a thread that closes the request meanwhile. */
	*out = wire;
	if (request->headers[0] && !WinHttpAddRequestHeaders(wire->request, request->headers, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD))
		return GetLastError();
	return WinHttpSendRequest(wire->request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, (void *)request->body, request->size, request->size, 0) ? 0 : GetLastError();
}

DWORD answer_wire(void *opened, WCHAR **head)
{
	struct wire *wire = opened;
	DWORD size = 0;
	*head = NULL;
	if (!WinHttpReceiveResponse(wire->request, NULL))
		return GetLastError();
	WinHttpQueryHeaders(wire->request, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, NULL, &size, NULL);
	*head = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + sizeof(WCHAR));
	if (!*head)
		return ERROR_NOT_ENOUGH_MEMORY;
	return WinHttpQueryHeaders(wire->request, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, *head, &size, NULL) ? 0 : GetLastError();
}

DWORD wire_available(void *opened, DWORD *size)
{
	return WinHttpQueryDataAvailable(((struct wire *)opened)->request, size) ? 0 : GetLastError();
}

DWORD read_wire(void *opened, void *buffer, DWORD size, DWORD *got)
{
	return WinHttpReadData(((struct wire *)opened)->request, buffer, size, got) ? 0 : GetLastError();
}
