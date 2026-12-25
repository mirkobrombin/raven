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
