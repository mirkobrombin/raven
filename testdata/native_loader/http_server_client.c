/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The system's HTTP server: addresses of a group, requests taken in the call and through a completion port, bodies in both directions, several
 * requests over one connection, and what the system answers by itself. */
#define _WIN32_WINNT 0x0601
#include <winsock2.h>
#include <windows.h>
#include <http.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)
#define PORT 18473

static int checks;
static HANDLE queue;
static HTTP_SERVER_SESSION_ID session;
static HTTP_URL_GROUP_ID group;
static ULONGLONG buffer[2048];
static HTTP_REQUEST *const request = (HTTP_REQUEST *)buffer;

static SOCKET connected(void)
{
	struct sockaddr_in address = {AF_INET, htons(PORT)};
	const SOCKET peer = socket(AF_INET, SOCK_STREAM, 0);
	const DWORD patience = 10000;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, (const char *)&patience, sizeof patience);
	return connect(peer, (const struct sockaddr *)&address, sizeof address) ? INVALID_SOCKET : peer;
}

static BOOL say(SOCKET peer, const char *text) { return send(peer, text, lstrlenA(text), 0) == lstrlenA(text); }

static const char *find(const char *text, const char *part)
{
	const int size = lstrlenA(part);
	for (; *text; ++text)
		if (CompareStringA(LOCALE_INVARIANT, 0, text, min(size, lstrlenA(text)), part, size) == CSTR_EQUAL)
			return text;
	return NULL;
}

/* What the peer hears until this text, or until the connection ends without one. */
static BOOL hears(SOCKET peer, const char *until, char *text, int room)
{
	int have = 0;
	text[0] = 0;
	while (have < room - 1 && !(until && find(text, until))) {
		const int got = recv(peer, text + have, 1, 0);
		if (got <= 0)
			return !until && !got;
		text[have += got] = 0;
	}
	return TRUE;
}

static BOOL same(const HTTP_KNOWN_HEADER *header, const char *text)
{
	return header->RawValueLength == lstrlenA(text) && !lstrcmpA(header->pRawValue, text);
}

static ULONG answer(HTTP_REQUEST_ID id, USHORT status, const char *body, ULONG flags, ULONG *sent)
{
	HTTP_RESPONSE response = {0};
	HTTP_UNKNOWN_HEADER own = {7, 3, "X-Probe", "yes"};
	HTTP_DATA_CHUNK chunk = {HttpDataChunkFromMemory};
	response.StatusCode = status;
	response.pReason = "Fine";
	response.ReasonLength = 4;
	response.Headers.UnknownHeaderCount = 1;
	response.Headers.pUnknownHeaders = &own;
	response.Headers.KnownHeaders[HttpHeaderContentType].pRawValue = "text/plain";
	response.Headers.KnownHeaders[HttpHeaderContentType].RawValueLength = 10;
	chunk.FromMemory.pBuffer = (void *)body;
	chunk.FromMemory.BufferLength = lstrlenA(body);
	response.EntityChunkCount = *body != 0;
	response.pEntityChunks = &chunk;
	return HttpSendHttpResponse(queue, id, flags, &response, NULL, sent, NULL, 0, NULL, NULL);
}

static int check_addresses(void)
{
	const HTTPAPI_VERSION version = HTTPAPI_VERSION_2, wrong = {3, 0};
	HTTP_BINDING_INFO binding = {{1}, NULL};
	CHECK(HttpInitialize(wrong, HTTP_INITIALIZE_SERVER, NULL) == ERROR_REVISION_MISMATCH);
	CHECK(!HttpInitialize(version, HTTP_INITIALIZE_SERVER, NULL));
	CHECK(!HttpCreateServerSession(version, &session, 0) && session);
	CHECK(!HttpCreateUrlGroup(session, &group, 0) && group);
	CHECK(!HttpCreateRequestQueue(version, NULL, NULL, 0, &queue) && queue);
	binding.RequestQueueHandle = queue;
	CHECK(!HttpSetUrlGroupProperty(group, HttpServerBindingProperty, &binding, sizeof binding));
	CHECK(HttpAddUrlToUrlGroup(group, L"http://localhost:18473/probe", 7, 0) == ERROR_INVALID_PARAMETER);
	CHECK(!HttpAddUrlToUrlGroup(group, L"http://localhost:18473/probe/", 7, 0));
	CHECK(!HttpAddUrlToUrlGroup(group, L"http://localhost:18473/probe/deeper/", 8, 0));
	CHECK(HttpAddUrlToUrlGroup(group, L"http://LOCALHOST:18473/Probe/", 9, 0) == ERROR_ALREADY_EXISTS);
	return 0;
}

static int check_request(void)
{
	static const char first[] = "GET /probe/a%20b?c=%20d HTTP/1.1\r\nHost: localhost:18473\r\nUser-Agent: probe\r\nX-Own: some value\r\n\r\n";
	char text[1024];
	ULONG size = 0;
	const SOCKET peer = connected();
	CHECK(peer != INVALID_SOCKET && say(peer, first));
	CHECK(HttpReceiveHttpRequest(queue, 0, 0, request, 16, &size, NULL) == ERROR_INSUFFICIENT_BUFFER);
	CHECK(HttpReceiveHttpRequest(queue, 0, 0, request, sizeof *request, &size, NULL) == ERROR_MORE_DATA && size > sizeof *request && request->RequestId);
	CHECK(!HttpReceiveHttpRequest(queue, request->RequestId, 0, request, size, &size, NULL));
	CHECK(request->Verb == HttpVerbGET && request->UrlContext == 7 && request->Version.MajorVersion == 1 && request->Version.MinorVersion == 1 && !request->Flags);
	CHECK(request->RawUrlLength == lstrlenA("/probe/a%20b?c=%20d") && !lstrcmpA(request->pRawUrl, "/probe/a%20b?c=%20d"));
	CHECK(!lstrcmpW(request->CookedUrl.pFullUrl, L"http://localhost:18473/probe/a b?c=%20d") && request->CookedUrl.HostLength == 2 * lstrlenW(L"localhost:18473"));
	CHECK(request->CookedUrl.AbsPathLength == 2 * lstrlenW(L"/probe/a b") && !lstrcmpW(request->CookedUrl.pQueryString, L"?c=%20d"));
	CHECK(same(&request->Headers.KnownHeaders[HttpHeaderHost], "localhost:18473") && same(&request->Headers.KnownHeaders[HttpHeaderUserAgent], "probe"));
	CHECK(request->Headers.UnknownHeaderCount == 1 && !lstrcmpA(request->Headers.pUnknownHeaders->pName, "X-Own") &&
		!lstrcmpA(request->Headers.pUnknownHeaders->pRawValue, "some value"));
	CHECK(request->Address.pRemoteAddress->sa_family == AF_INET && ((struct sockaddr_in *)request->Address.pLocalAddress)->sin_port == htons(PORT));
	CHECK(!answer(request->RequestId, 200, "hello", 0, &size) && size);
	CHECK(hears(peer, "hello", text, sizeof text) && find(text, "HTTP/1.1 200 Fine\r\n") == text && find(text, "Content-Length: 5\r\n") && find(text, "X-Probe: yes\r\n") &&
		find(text, "Server: Microsoft-HTTPAPI/2.0\r\n") && find(text, "Date: "));
	CHECK(answer(request->RequestId, 200, "again", 0, &size) == ERROR_CONNECTION_INVALID);
	/* The same connection again, with a body in two parts, and the longer address. */
	CHECK(say(peer, "POST /PROBE/deeper/x HTTP/1.1\r\nHost: localhost:18473\r\nContent-Length: 10\r\n\r\n01234"));
	CHECK(!HttpReceiveHttpRequest(queue, 0, 0, request, sizeof buffer, &size, NULL) && request->UrlContext == 8 && request->Verb == HttpVerbPOST);
	CHECK(request->Flags & HTTP_REQUEST_FLAG_MORE_ENTITY_BODY_EXISTS);
	CHECK(!HttpReceiveRequestEntityBody(queue, request->RequestId, 0, text, sizeof text, &size, NULL) && size == 5 && text[4] == '4');
	CHECK(say(peer, "56789") && !HttpReceiveRequestEntityBody(queue, request->RequestId, 0, text, sizeof text, &size, NULL) && size == 5 && text[0] == '5');
	CHECK(HttpReceiveRequestEntityBody(queue, request->RequestId, 0, text, sizeof text, &size, NULL) == ERROR_HANDLE_EOF);
	/* An answer in parts without a length ends with the connection. */
	HTTP_DATA_CHUNK part = {HttpDataChunkFromMemory};
	part.FromMemory.pBuffer = (void *)"second";
	part.FromMemory.BufferLength = 6;
	CHECK(!answer(request->RequestId, 404, "first ", HTTP_SEND_RESPONSE_FLAG_MORE_DATA, &size));
	CHECK(!HttpSendResponseEntityBody(queue, request->RequestId, 0, 1, &part, &size, NULL, 0, NULL, NULL) && size == 6);
	CHECK(hears(peer, NULL, text, sizeof text) && find(text, "HTTP/1.1 404 Fine\r\n") == text && find(text, "Connection: close\r\n") && find(text, "\r\n\r\nfirst second"));
	closesocket(peer);
	return 0;
}

static int check_port(void)
{
	const HANDLE port = CreateIoCompletionPort(queue, NULL, 77, 0);
	OVERLAPPED work = {0}, body = {0}, gone = {0}, *finished = NULL;
	ULONG_PTR key = 0;
	DWORD size = 0;
	char text[1024];
	CHECK(port);
	CHECK(HttpReceiveHttpRequest(queue, 0, HTTP_RECEIVE_REQUEST_FLAG_COPY_BODY, request, sizeof buffer, NULL, &work) == ERROR_IO_PENDING);
	const SOCKET peer = connected();
	CHECK(peer != INVALID_SOCKET && say(peer, "PUT /probe/chunks HTTP/1.1\r\nHost: localhost:18473\r\nTransfer-Encoding: chunked\r\n\r\n"));
	CHECK(GetQueuedCompletionStatus(port, &size, &key, &finished, 10000) && finished == &work && key == 77 && size && request->Verb == HttpVerbPUT);
	CHECK(HttpReceiveRequestEntityBody(queue, request->RequestId, 0, text, sizeof text, NULL, &body) == ERROR_IO_PENDING);
	CHECK(say(peer, "4;note=1\r\nwxyz\r\n") && GetQueuedCompletionStatus(port, &size, &key, &finished, 10000) && finished == &body && size == 4 && text[3] == 'z');
	CHECK(HttpReceiveRequestEntityBody(queue, request->RequestId, 0, text, sizeof text, NULL, &body) == ERROR_IO_PENDING && say(peer, "0\r\n\r\n"));
	CHECK(!GetQueuedCompletionStatus(port, &size, &key, &finished, 10000) && finished == &body && GetLastError() == ERROR_HANDLE_EOF);
	CHECK(HttpWaitForDisconnect(queue, request->ConnectionId, &gone) == ERROR_IO_PENDING);
	CHECK(!answer(request->RequestId, 204, "", 0, &size) && hears(peer, "\r\n\r\n", text, sizeof text) && !find(text, "Content-Length"));
	closesocket(peer);
	CHECK(GetQueuedCompletionStatus(port, &size, &key, &finished, 10000) && finished == &gone);
	/* An operation that waits ends when it is called off. */
	CHECK(HttpReceiveHttpRequest(queue, 0, 0, request, sizeof buffer, NULL, &work) == ERROR_IO_PENDING && CancelIoEx(queue, &work));
	CHECK(!GetQueuedCompletionStatus(port, &size, &key, &finished, 10000) && finished == &work && GetLastError() == ERROR_OPERATION_ABORTED);
	CloseHandle(port);
	return 0;
}

static int check_system(void)
{
	static const struct { const char *request, *status; } cases[] = {
		{"GET /elsewhere HTTP/1.1\r\nHost: localhost:18473\r\n\r\n", "HTTP/1.1 404 "}, {"GET /probe/ HTTP/1.1\r\nHost: other\r\n\r\n", "HTTP/1.1 404 "},
		{"GET /probe/ HTTP/1.1\r\n\r\n", "HTTP/1.1 400 "}, {"nonsense\r\n\r\n", "HTTP/1.1 400 "}};
	HTTP_STATE_INFO state = {{1}, HttpEnabledStateInactive};
	char text[2048];
	for (int index = 0; index < (int)ARRAYSIZE(cases); ++index) {
		const SOCKET peer = connected();
		CHECK(peer != INVALID_SOCKET && say(peer, cases[index].request) && hears(peer, NULL, text, sizeof text) && find(text, cases[index].status) == text);
		closesocket(peer);
	}
	CHECK(!HttpSetUrlGroupProperty(group, HttpServerStateProperty, &state, sizeof state));
	const SOCKET peer = connected();
	CHECK(say(peer, "GET /probe/ HTTP/1.1\r\nHost: localhost\r\n\r\n") && hears(peer, NULL, text, sizeof text) && find(text, "HTTP/1.1 503 ") == text);
	closesocket(peer);
	CHECK(!HttpRemoveUrlFromUrlGroup(group, L"http://localhost:18473/probe/", 0) &&
		HttpRemoveUrlFromUrlGroup(group, L"http://localhost:18473/probe/", 0) == ERROR_FILE_NOT_FOUND);
	CHECK(!HttpCloseUrlGroup(group) && connected() == INVALID_SOCKET);
	CHECK(!HttpCloseServerSession(session) && !HttpCloseRequestQueue(queue) && !HttpTerminate(HTTP_INITIALIZE_SERVER, NULL));
	/* The first version of the API names addresses on the queue itself. */
	const HTTPAPI_VERSION older = HTTPAPI_VERSION_1;
	CHECK(!HttpInitialize(older, HTTP_INITIALIZE_SERVER, NULL) && !HttpCreateHttpHandle(&queue, 0) && !HttpAddUrl(queue, L"http://+:18473/", NULL));
	CHECK(HttpAddUrl(queue, L"http://+:18473/", NULL) == ERROR_ALREADY_EXISTS);
	CHECK(!HttpRemoveUrl(queue, L"http://+:18473/") && CloseHandle(queue) && !HttpTerminate(HTTP_INITIALIZE_SERVER, NULL));
	return 0;
}

void raven_entry(void)
{
	static int (*const parts[])(void) = {check_addresses, check_request, check_port, check_system};
	static const char *const names[] = {"addresses", "requests", "completion port", "answers of the system"};
	const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
	WSADATA data;
	char line[128];
	DWORD done;
	int failures = 0;
	WSAStartup(MAKEWORD(2, 2), &data);
	for (int index = 0; !failures && index < (int)ARRAYSIZE(parts); ++index) {
		const int failed = parts[index]();
		if (failed)
			WriteFile(output, line, wsprintfA(line, "FAIL %s, line %d, error %lu\r\n", names[index], failed, GetLastError()), &done, NULL);
		failures += failed != 0;
	}
	if (!failures)
		WriteFile(output, line, wsprintfA(line, "%d checks passed\r\n", checks), &done, NULL);
	ExitProcess(failures);
}
