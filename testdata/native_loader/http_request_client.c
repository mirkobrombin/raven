/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The HTTP client of scripts, WinHttp.WinHttpRequest.5.1, made by its name and called both by its methods and as a script does, against a
 * server of this program: headers both ways, bodies of text and bytes, redirects, a request that goes on beside the program and those who
 * listen to it, and what it refuses. */
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <winsock2.h>
#include <windows.h>
#include <ole2.h>
#include <olectl.h>
#include <initguid.h>
#include <httprequest.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)
#define PORT 18474
#define BASE L"http://127.0.0.1:18474"
#define BEFORE_OPEN HRESULT_FROM_WIN32(12100)
#define BEFORE_SEND HRESULT_FROM_WIN32(12101)

static int checks;
static SOCKET listener;
static IWinHttpRequest *request;
static VARIANT nothing;

/* ---- the server ---- */

static int find(const char *text, const char *part)
{
	const int size = lstrlenA(part);
	for (int at = 0; text[at]; ++at)
		if (CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, text + at, min(size, lstrlenA(text + at)), part, size) == CSTR_EQUAL)
			return at;
	return -1;
}

static void say(SOCKET peer, const char *text) { send(peer, text, lstrlenA(text), 0); }

/* The path "/echo" answers with what was sent, "/head" with a header the client had to send, "/slow" after a while, "/away" elsewhere. */
static void serve(SOCKET peer)
{
	static char heard[8192], answer[8192];
	int have = 0, end = -1, length = 0, at;
	while (end < 0 || have < end + 4 + length) {
		const int got = recv(peer, heard + have, (int)sizeof heard - 1 - have, 0);
		if (got <= 0)
			return;
		heard[have += got] = 0;
		if (end < 0 && (end = find(heard, "\r\n\r\n")) >= 0 && (at = find(heard, "\r\nContent-Length:")) >= 0 && at < end)
			for (at += 17; heard[at] == ' ' || (heard[at] >= '0' && heard[at] <= '9'); ++at)
				length = heard[at] == ' ' ? 0 : length * 10 + heard[at] - '0';
	}
	if (find(heard, " /echo") >= 0) {
		wsprintfA(answer, "HTTP/1.1 200 Fine\r\nContent-Type: text/plain; charset=utf-8\r\nX-Method: %c\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", heard[0], length);
		say(peer, answer);
		send(peer, heard + end + 4, length, 0);
	} else if (find(heard, " /head") >= 0) {
		say(peer, find(heard, "\r\nX-Raven: here\r\n") >= 0 ? "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\nyes" : "HTTP/1.1 400 Bad\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	} else if (find(heard, " /away") >= 0) {
		say(peer, "HTTP/1.1 302 Found\r\nLocation: /latin?q=1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	} else if (find(heard, " /latin?q=1 ") >= 0) {
		say(peer, "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=iso-8859-1\r\nContent-Length: 3\r\nConnection: close\r\n\r\nper");
	} else if (find(heard, " /slow") >= 0) {
		Sleep(1500);
		say(peer, "HTTP/1.1 200 OK\r\nContent-Type: text/slow\r\nContent-Length: 4\r\nConnection: close\r\n\r\nlate");
	} else {
		say(peer, "HTTP/1.1 404 Not here\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	}
}

static DWORD WINAPI server(void *context)
{
	SOCKET peer;
	while ((peer = accept(listener, NULL, NULL)) != INVALID_SOCKET) {
		serve(peer);
		shutdown(peer, SD_SEND);
		closesocket(peer);
	}
	return 0;
}

static BOOL start_server(void)
{
	WSADATA about;
	struct sockaddr_in address = {AF_INET, htons(PORT)};
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	return !WSAStartup(0x202, &about) && (listener = socket(AF_INET, SOCK_STREAM, 0)) != INVALID_SOCKET && !bind(listener, (const struct sockaddr *)&address, sizeof address) &&
		!listen(listener, 5) && CreateThread(NULL, 0, server, NULL, 0, NULL);
}

/* ---- helpers ---- */
