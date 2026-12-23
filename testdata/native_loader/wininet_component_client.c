#include <winsock2.h>
#include <windows.h>
#include <wininet.h>

// WinINet against servers of this program's own on the loopback address: HTTP with cookies, redirects, credentials, a proxy, compressed
// answers, uploads in parts and moves inside an answer, in the synchronous and the asynchronous mode, closing a request that waits; FTP
// with files and listings; the cache, URLs and times. Returns 0, or the line of the check that failed.
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static int length_of(const char *text) { return lstrlenA(text); }

static const char *find(const char *text, const char *part)
{
	for (; *text; ++text) {
		int index = 0;
		while (part[index] && text[index] == part[index])
			++index;
		if (!part[index])
			return text;
	}
	return NULL;
}

static int starts(const char *text, const char *part) { return find(text, part) == text; }

static SOCKET listen_on(WORD *port)
{
	struct sockaddr_in address = {AF_INET};
	int length = sizeof address;
	const SOCKET made = socket(AF_INET, SOCK_STREAM, 0);
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(made, (struct sockaddr *)&address, sizeof address) || listen(made, 8) || getsockname(made, (struct sockaddr *)&address, &length))
		return INVALID_SOCKET;
	*port = ntohs(address.sin_port);
	return made;
}

static void send_text(SOCKET peer, const char *text) { send(peer, text, length_of(text), 0); }

// ---- the HTTP server ----

static SOCKET http_listener;
static HANDLE slow_reached;

static void answer(SOCKET peer, const char *head, const char *body, int size)
{
	char line[64];
	wsprintfA(line, "Content-Length: %d\r\n", size);
	send_text(peer, "HTTP/1.1 ");
	send_text(peer, head);
	send_text(peer, line);
	send_text(peer, "Connection: close\r\n\r\n");
	send(peer, body, size, 0);
}

static void answer_text(SOCKET peer, const char *head, const char *body) { answer(peer, head, body, length_of(body)); }

// Answers a header's value, up to the end of its line, or "none".
static void echo(SOCKET peer, const char *request, const char *header)
{
	char value[256] = "none";
	const char *at = find(request, header);
	if (at) {
		int length = 0;
		for (at += length_of(header); at[length] != '\r' && length < 255; ++length)
			value[length] = at[length];
		value[length] = 0;
	}
	answer_text(peer, "200 OK\r\n", value);
}

static DWORD WINAPI serve_http(void *unused)
{
	static const char letters[] = "abcdefghijklmnopqrstuvwxyz";
	static const BYTE packed[] = {31, 139, 8, 0, 0, 0, 0, 0, 2, 255, 43, 205, 43, 72, 76, 206, 78, 77, 81, 40, 69, 103, 0, 0, 165, 110, 75, 201, 26, 0, 0, 0};
	static char request[4096];
	for (;;) {
		SOCKET peer = accept(http_listener, NULL, NULL);
		int size = 0;
		const char *body = NULL;
		if (peer == INVALID_SOCKET)
			return 0;
		while (!body && size < (int)sizeof request - 1) {
			const int got = recv(peer, request + size, sizeof request - 1 - size, 0);
			if (got <= 0)
				break;
			size += got;
			request[size] = 0;
			body = find(request, "\r\n\r\n");
		}
		if (body && starts(request, "GET /plain "))
			answer_text(peer, find(request, "\r\nUser-Agent: raven-test\r\n") ? "200 OK\r\nX-Raven: yes\r\nContent-Type: text/plain\r\n" : "400 Agent\r\n", "Hello");
		else if (body && starts(request, "GET /cookie "))
			answer_text(peer, "200 OK\r\nSet-Cookie: first=1; path=/\r\nSet-Cookie: hidden=2; path=/; HttpOnly\r\n", "set");
		else if (body && starts(request, "GET /echo-cookie "))
			echo(peer, request, "\r\nCookie: ");
		else if (body && starts(request, "GET /moved "))
			answer_text(peer, "302 Found\r\nLocation: plain\r\n", "");
		else if (body && starts(request, "POST /form "))
			answer_text(peer, "303 See Other\r\nLocation: /plain\r\n", "");
		else if (body && starts(request, "GET /basic "))
			answer_text(peer, find(request, "\r\nAuthorization: Basic dXNlcjpzZWNyZXQ=\r\n") ? "200 OK\r\n" : "401 No\r\nWWW-Authenticate: Basic realm=\"raven\"\r\n", "basic");
		else if (body && starts(request, "GET /digest "))
			answer_text(peer, find(request, "20c714f1e81064fe39d2ff7244772abb") ? "200 OK\r\n" :
				"401 No\r\nWWW-Authenticate: Digest realm=\"raven\", nonce=\"abc123\"\r\n", "digest");
		else if (body && starts(request, "GET http://nowhere.test/through "))
			answer_text(peer, "200 OK\r\n", "proxied");
		else if (body && starts(request, "GET /packed "))
			answer(peer, find(request, "\r\nAccept-Encoding: gzip, deflate\r\n") ? "200 OK\r\nContent-Encoding: gzip\r\n" : "400 Coding\r\n", (const char *)packed, sizeof packed);
		else if (body && starts(request, "GET /letters") && find(request, "\r\nRange: bytes=20-\r\n"))
			answer(peer, "206 Partial Content\r\nContent-Range: bytes 20-25/26\r\n", letters + 20, 6);
		else if (body && starts(request, "GET /letters"))
			answer(peer, "200 OK\r\n", letters, 26);
		else if (body && starts(request, "POST /upload ") && find(request, "\r\nContent-Length: 11\r\n")) {
			while (size - (int)(body + 4 - request) < 11) {
				const int got = recv(peer, request + size, sizeof request - 1 - size, 0);
				if (got <= 0)
					break;
				size += got;
			}
			answer(peer, "201 Created\r\n", body + 4, 11);
		} else if (body && starts(request, "GET /slow ")) {
			// The answer never comes: the program closes the request, which ends the connection.
			SetEvent(slow_reached);
			recv(peer, request, sizeof request, 0);
		} else if (body) {
			answer_text(peer, "404 Not Found\r\n", "");
		}
		closesocket(peer);
	}
}

// ---- the FTP server ----

static SOCKET ftp_listener;
static char stored[64];

static DWORD WINAPI serve_ftp(void *unused)
{
	SOCKET peer = accept(ftp_listener, NULL, NULL), waiting = INVALID_SOCKET, data;
	char line[256], reply[128];
	send_text(peer, "220-Welcome\r\n220 Ready\r\n");
	for (;;) {
		int size = 0;
		while (size < (int)sizeof line - 1 && (!size || line[size - 1] != '\n')) {
			const int got = recv(peer, line + size, 1, 0);
			if (got <= 0) {
				closesocket(peer);
				return 0;
			}
			size += got;
		}
		line[size] = 0;
		if (starts(line, "USER raven\r")) {
			send_text(peer, "331 Password\r\n");
		} else if (starts(line, "PASS secret\r")) {
			send_text(peer, "230 In\r\n");
		} else if (starts(line, "TYPE ") || starts(line, "CWD /files\r")) {
			send_text(peer, "200 Fine\r\n");
		} else if (starts(line, "PWD")) {
			send_text(peer, "257 \"/a \"\"b\"\"\" is the directory\r\n");
		} else if (starts(line, "SIZE a.txt")) {
			send_text(peer, "213 9\r\n");
		} else if (starts(line, "PASV")) {
			WORD port;
			waiting = listen_on(&port);
			// The address is not the server's, as behind a translation of addresses.
			wsprintfA(reply, "227 Entering Passive Mode (10,1,2,3,%d,%d)\r\n", port >> 8, port & 255);
			send_text(peer, reply);
		} else if (starts(line, "RETR a.txt") || starts(line, "LIST") || starts(line, "STOR b.txt")) {
			send_text(peer, "150 Here it comes\r\n");
			data = accept(waiting, NULL, NULL);
			closesocket(waiting);
			if (starts(line, "RETR"))
				send_text(data, "some text");
			else if (starts(line, "LIST"))
				send_text(data, "total 2\r\ndrwxr-xr-x 2 user group 4096 Jan  5 2020 a folder\r\n-rw-r--r-- 1 user group 9 Mar 14 2021 a.txt\r\n"
					"-rw-r--r-- 1 user group 5000000000 Mar 14 2021 big.bin\r\n");
			else
				while ((size = recv(data, stored + length_of(stored), sizeof stored - 1 - length_of(stored), 0)) > 0)
					;
			closesocket(data);
			send_text(peer, "226 Done\r\n");
		} else if (starts(line, "QUIT")) {
			send_text(peer, "221 Bye\r\n");
			closesocket(peer);
			return 0;
		} else {
			send_text(peer, "550 No\r\n");
		}
	}
}

// ---- synchronous requests ----

static char body[256];

static int read_body(HINTERNET request)
{
	DWORD got = 0;
	if (!InternetReadFile(request, body, sizeof body - 1, &got))
		return -1;
	body[got] = 0;
	return got;
}

static int body_is(HINTERNET request, const char *wanted) { return read_body(request) == length_of(wanted) && !lstrcmpA(body, wanted); }

static DWORD status_of(HINTERNET request)
{
	DWORD status = 0, size = sizeof status;
	HttpQueryInfoW(request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, NULL);
	return status;
}

static HINTERNET get(HINTERNET connection, const WCHAR *path, DWORD flags)
{
	HINTERNET request = HttpOpenRequestW(connection, NULL, path, NULL, NULL, NULL, flags, 0);
	if (request && !HttpSendRequestW(request, NULL, 0, NULL, 0)) {
		InternetCloseHandle(request);
		return NULL;
	}
	return request;
}
