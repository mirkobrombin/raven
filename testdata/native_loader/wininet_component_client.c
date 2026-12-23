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

static int check_http(HINTERNET session, WORD port)
{
	WCHAR text[256], url[128];
	DWORD size = sizeof text, number = 0, room;
	HINTERNET connection = InternetConnectW(session, L"127.0.0.1", port, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0), request;
	INTERNET_BUFFERSW buffers = {sizeof buffers};
	CHECK(connection);
	request = get(connection, L"/plain", 0);
	CHECK(request);
	CHECK(status_of(request) == 200);
	lstrcpyW(text, L"X-Raven");
	CHECK(HttpQueryInfoW(request, HTTP_QUERY_CUSTOM, text, &size, NULL) && !lstrcmpW(text, L"yes") && size == 6);
	size = sizeof text;
	CHECK(HttpQueryInfoW(request, HTTP_QUERY_CONTENT_TYPE, text, &size, NULL) && !lstrcmpW(text, L"text/plain"));
	size = 4;
	CHECK(!HttpQueryInfoW(request, HTTP_QUERY_CONTENT_TYPE, text, &size, NULL) && GetLastError() == ERROR_INSUFFICIENT_BUFFER && size == 22);
	size = sizeof text;
	CHECK(!HttpQueryInfoW(request, HTTP_QUERY_ETAG, text, &size, NULL) && GetLastError() == ERROR_HTTP_HEADER_NOT_FOUND);
	CHECK(InternetQueryDataAvailable(request, &number, 0, 0) && number == 5);
	CHECK(body_is(request, "Hello"));
	CHECK(!read_body(request));
	size = sizeof text;
	wsprintfW(url, L"http://127.0.0.1:%d/plain", port);
	CHECK(InternetQueryOptionW(request, INTERNET_OPTION_URL, text, &size) && !lstrcmpW(text, url) && size == (DWORD)lstrlenW(url));
	size = sizeof number;
	CHECK(InternetQueryOptionW(request, INTERNET_OPTION_HANDLE_TYPE, &number, &size) && number == INTERNET_HANDLE_TYPE_HTTP_REQUEST);
	CHECK(InternetCloseHandle(request));
	CHECK(!InternetCloseHandle(request) && GetLastError() == ERROR_INVALID_HANDLE);

	// Cookies: kept from an answer, sent back, and shown to the program unless they are the server's alone.
	request = get(connection, L"/cookie", 0);
	CHECK(request && body_is(request, "set"));
	InternetCloseHandle(request);
	request = get(connection, L"/echo-cookie", 0);
	CHECK(request && body_is(request, "first=1; hidden=2"));
	InternetCloseHandle(request);
	request = get(connection, L"/echo-cookie", INTERNET_FLAG_NO_COOKIES);
	CHECK(request && body_is(request, "none"));
	InternetCloseHandle(request);
	size = ARRAYSIZE(text);
	CHECK(InternetGetCookieW(url, NULL, text, &size) && !lstrcmpW(text, L"first=1") && size == 8);
	CHECK(InternetSetCookieW(url, L"first", L"gone; expires=Thu, 01-Jan-1970 00:00:01 GMT; path=/"));
	size = ARRAYSIZE(text);
	CHECK(!InternetGetCookieW(url, NULL, text, &size) && GetLastError() == ERROR_NO_MORE_ITEMS);

	request = get(connection, L"/moved", 0);
	CHECK(request && status_of(request) == 200 && body_is(request, "Hello"));
	InternetCloseHandle(request);
	request = get(connection, L"/moved", INTERNET_FLAG_NO_AUTO_REDIRECT);
	CHECK(request && status_of(request) == 302);
	InternetCloseHandle(request);
	request = HttpOpenRequestW(connection, L"POST", L"/form", NULL, NULL, NULL, 0, 0);
	CHECK(request && HttpSendRequestA(request, "Content-Type: text/plain", (DWORD)-1, "x", 1) && status_of(request) == 200 && body_is(request, "Hello"));
	InternetCloseHandle(request);

	// Credentials: given with a request after the server asked for them, and with the connection.
	request = get(connection, L"/basic", 0);
	CHECK(request && status_of(request) == 401);
	CHECK(InternetSetOptionW(request, INTERNET_OPTION_USERNAME, (void *)L"user", 4) && InternetSetOptionW(request, INTERNET_OPTION_PASSWORD, (void *)L"secret", 6));
	CHECK(HttpSendRequestW(request, NULL, 0, NULL, 0) && status_of(request) == 200 && body_is(request, "basic"));
	InternetCloseHandle(request);
	{
		HINTERNET known = InternetConnectA(session, "127.0.0.1", port, "user", "secret", INTERNET_SERVICE_HTTP, 0, 0);
		request = known ? get(known, L"/digest", 0) : NULL;
		CHECK(request && status_of(request) == 200 && body_is(request, "digest"));
		// What was opened on a connection closes with it.
		InternetCloseHandle(known);
		CHECK(!InternetCloseHandle(request));
	}

	// An upload in parts, whose length is known when it ends.
	request = HttpOpenRequestW(connection, L"POST", L"/upload", NULL, NULL, NULL, 0, 0);
	buffers.dwBufferTotal = 11;
	CHECK(request && HttpSendRequestExW(request, &buffers, NULL, 0, 0));
	CHECK(InternetWriteFile(request, "Hello ", 6, &number) && number == 6 && InternetWriteFile(request, "Raven", 5, &number) && number == 5);
	CHECK(HttpEndRequestW(request, NULL, 0, 0) && status_of(request) == 201 && body_is(request, "Hello Raven"));
	InternetCloseHandle(request);

	number = TRUE;
	CHECK(InternetSetOptionW(connection, INTERNET_OPTION_HTTP_DECODING, &number, sizeof number));
	request = get(connection, L"/packed", 0);
	CHECK(request && status_of(request) == 200 && body_is(request, "unpacked unpacked unpacked"));
	InternetCloseHandle(request);
	number = FALSE;
	CHECK(InternetSetOptionW(connection, INTERNET_OPTION_HTTP_DECODING, &number, sizeof number));

	request = get(connection, L"/letters", 0);
	CHECK(request && InternetReadFile(request, body, 3, &number) && number == 3 && body[2] == 'c');
	CHECK(InternetSetFilePointer(request, 20, NULL, FILE_BEGIN, 0) == 20);
	CHECK(body_is(request, "uvwxyz"));
	InternetCloseHandle(request);

	// An answer kept in a file, which stays in the cache under its address.
	request = get(connection, L"/letters.txt", INTERNET_FLAG_NEED_FILE);
	size = sizeof text;
	CHECK(request && InternetQueryOptionW(request, INTERNET_OPTION_DATAFILE_NAME, text, &size) && read_body(request) == 26);
	InternetCloseHandle(request);
	wsprintfW(url, L"http://127.0.0.1:%d/letters.txt", port);
	{
		static BYTE block[4096];
		INTERNET_CACHE_ENTRY_INFOW *entry = (INTERNET_CACHE_ENTRY_INFOW *)block;
		room = 0;
		CHECK(!GetUrlCacheEntryInfoW(url, NULL, &room) && GetLastError() == ERROR_INSUFFICIENT_BUFFER && room > sizeof *entry);
		room = sizeof block;
		CHECK(GetUrlCacheEntryInfoW(url, entry, &room) && !lstrcmpW(entry->lpszSourceUrlName, url) && !lstrcmpW(entry->lpszLocalFileName, text) &&
			entry->dwSizeLow == 26);
	}
	request = get(connection, L"/letters.txt", INTERNET_FLAG_FROM_CACHE);
	CHECK(request && read_body(request) == 26);
	InternetCloseHandle(request);
	CHECK(DeleteUrlCacheEntryW(url) && GetFileAttributesW(text) == INVALID_FILE_ATTRIBUTES);
	CHECK(!DeleteUrlCacheEntryW(url) && GetLastError() == ERROR_FILE_NOT_FOUND);
	InternetCloseHandle(connection);
	return 0;
}

static int check_proxy(WORD port)
{
	WCHAR proxy[64];
	HINTERNET session, request;
	wsprintfW(proxy, L"http=127.0.0.1:%d", port);
	session = InternetOpenW(L"raven-test", INTERNET_OPEN_TYPE_PROXY, proxy, L"127.*", 0);
	CHECK(session);
	request = InternetOpenUrlA(session, "http://nowhere.test/through", NULL, 0, 0, 0);
	CHECK(request && body_is(request, "proxied"));
	wsprintfW(proxy, L"http://127.0.0.1:%d/plain", port);
	request = InternetOpenUrlW(session, proxy, NULL, 0, 0, 0);
	CHECK(request && body_is(request, "Hello"));
	InternetCloseHandle(session);
	return 0;
}

// ---- the asynchronous mode ----

static volatile LONG seen, closings;
static HANDLE finished;
static INTERNET_ASYNC_RESULT outcome;

static void CALLBACK notified(HINTERNET handle, DWORD_PTR context, DWORD status, void *information, DWORD size)
{
	if (status == INTERNET_STATUS_HANDLE_CLOSING)
		InterlockedIncrement(&closings);
	if (context != 7)
		return;
	if (status == INTERNET_STATUS_SENDING_REQUEST)
		InterlockedOr(&seen, 1);
	if (status == INTERNET_STATUS_REQUEST_SENT && seen == 1)
		InterlockedOr(&seen, 2);
	if (status == INTERNET_STATUS_RESPONSE_RECEIVED && seen == 3)
		InterlockedOr(&seen, 4);
	if (status == INTERNET_STATUS_REQUEST_COMPLETE) {
		outcome = *(INTERNET_ASYNC_RESULT *)information;
		SetEvent(finished);
	}
}

static int check_async(WORD port)
{
	HINTERNET session = InternetOpenW(L"raven-test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, INTERNET_FLAG_ASYNC), connection, request;
	INTERNET_BUFFERSA buffers = {sizeof buffers};
	finished = CreateEventW(NULL, FALSE, FALSE, NULL);
	CHECK(session && InternetSetStatusCallbackW(session, notified) == NULL);
	connection = InternetConnectW(session, L"127.0.0.1", port, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 7);
	request = connection ? HttpOpenRequestW(connection, NULL, L"/plain", NULL, NULL, NULL, 0, 7) : NULL;
	CHECK(request);
	CHECK(!HttpSendRequestW(request, NULL, 0, NULL, 0) && GetLastError() == ERROR_IO_PENDING);
	CHECK(WaitForSingleObject(finished, 20000) == WAIT_OBJECT_0 && outcome.dwResult && !outcome.dwError && seen == 7);
	buffers.lpvBuffer = body;
	buffers.dwBufferLength = 5;
	if (!InternetReadFileExA(request, &buffers, 0, 7)) {
		CHECK(GetLastError() == ERROR_IO_PENDING);
		CHECK(WaitForSingleObject(finished, 20000) == WAIT_OBJECT_0 && outcome.dwResult);
	}
	CHECK(buffers.dwBufferLength == 5 && body[0] == 'H' && body[4] == 'o');
	closings = 0;
	InternetCloseHandle(request);
	// The thread that told of the last answer may still hold the request, which is told closed when it lets go.
	for (int turn = 0; turn < 500 && !closings; ++turn)
		Sleep(10);
	CHECK(closings == 1);

	// A request the server leaves without an answer ends when the program closes it.
	request = HttpOpenRequestW(connection, NULL, L"/slow", NULL, NULL, NULL, 0, 7);
	CHECK(request && !HttpSendRequestW(request, NULL, 0, NULL, 0) && GetLastError() == ERROR_IO_PENDING);
	CHECK(WaitForSingleObject(slow_reached, 20000) == WAIT_OBJECT_0);
	InternetCloseHandle(request);
	CHECK(WaitForSingleObject(finished, 10000) == WAIT_OBJECT_0 && !outcome.dwResult && outcome.dwError == ERROR_INTERNET_OPERATION_CANCELLED);
	InternetCloseHandle(session);
	return 0;
}

// ---- FTP ----

static int check_ftp(HINTERNET session, WORD port)
{
	WCHAR folder[MAX_PATH], file[MAX_PATH], text[64];
	WIN32_FIND_DATAW found;
	SYSTEMTIME time;
	DWORD size = ARRAYSIZE(text), number, high = 1;
	HANDLE local;
	HINTERNET connection = InternetConnectW(session, L"127.0.0.1", port, L"raven", L"secret", INTERNET_SERVICE_FTP, INTERNET_FLAG_PASSIVE, 0), handle;
	CHECK(connection);
	CHECK(FtpGetCurrentDirectoryW(connection, text, &size) && !lstrcmpW(text, L"/a \"b\"") && size == 6);
	CHECK(FtpSetCurrentDirectoryA(connection, "/files"));
	CHECK(!FtpDeleteFileW(connection, L"a.txt") && GetLastError() == ERROR_INTERNET_EXTENDED_ERROR);
	size = ARRAYSIZE(text);
	CHECK(InternetGetLastResponseInfoW(&number, text, &size) && number == 550 && text[4] == L'N');

	handle = FtpOpenFileW(connection, L"a.txt", GENERIC_READ, FTP_TRANSFER_TYPE_BINARY, 0);
	CHECK(handle && FtpGetFileSize(handle, &high) == 9 && !high);
	CHECK(!FtpDeleteFileW(connection, L"b.txt") && GetLastError() == ERROR_FTP_TRANSFER_IN_PROGRESS);
	CHECK(body_is(handle, "some text"));
	InternetCloseHandle(handle);

	handle = FtpFindFirstFileW(connection, L"*.*", &found, 0, 0);
	CHECK(handle && !lstrcmpW(found.cFileName, L"a folder") && found.dwFileAttributes == FILE_ATTRIBUTE_DIRECTORY);
	CHECK(FileTimeToSystemTime(&found.ftLastWriteTime, &time) && time.wYear == 2020 && time.wMonth == 1 && time.wDay == 5);
	CHECK(InternetFindNextFileW(handle, &found) && !lstrcmpW(found.cFileName, L"a.txt") && found.nFileSizeLow == 9);
	CHECK(InternetFindNextFileW(handle, &found) && found.nFileSizeHigh == 1 && found.nFileSizeLow == 705032704);
	CHECK(!InternetFindNextFileW(handle, &found) && GetLastError() == ERROR_NO_MORE_FILES);
	InternetCloseHandle(handle);

	GetTempPathW(MAX_PATH, folder);
	CHECK(GetTempFileNameW(folder, L"rvn", 0, file));
	CHECK(FtpGetFileW(connection, L"a.txt", file, FALSE, FILE_ATTRIBUTE_NORMAL, FTP_TRANSFER_TYPE_BINARY, 0));
	local = CreateFileW(file, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	CHECK(ReadFile(local, body, sizeof body, &number, NULL) && number == 9 && body[0] == 's');
	CloseHandle(local);
	CHECK(FtpPutFileW(connection, file, L"b.txt", FTP_TRANSFER_TYPE_BINARY, 0) && !lstrcmpA(stored, "some text"));
	DeleteFileW(file);
	InternetCloseHandle(connection);
	return 0;
}

// ---- texts ----

static int check_texts(void)
{
	static const char url[] = "http://user:pass@host.example:8080/a/b.html?q=1#there";
	char host[32], text[128];
	URL_COMPONENTSA parts = {sizeof parts};
	SYSTEMTIME time = {2026, 12, 2, 22, 7, 8, 9, 0}, back;
	DWORD size = sizeof text;
	parts.lpszHostName = host;
	parts.dwHostNameLength = sizeof host;
	parts.dwUrlPathLength = parts.dwExtraInfoLength = parts.dwUserNameLength = parts.dwPasswordLength = 1;
	CHECK(InternetCrackUrlA(url, 0, 0, &parts));
	CHECK(parts.nScheme == INTERNET_SCHEME_HTTP && parts.nPort == 8080 && !lstrcmpA(host, "host.example") && parts.dwHostNameLength == 12);
	CHECK(parts.lpszUrlPath == url + 34 && parts.dwUrlPathLength == 9 && parts.dwExtraInfoLength == 10 && parts.dwUserNameLength == 4 && parts.dwPasswordLength == 4);
	CHECK(InternetCreateUrlA(&parts, 0, text, &size) && !lstrcmpA(text, url) && size == sizeof url - 1);
	CHECK(!InternetCrackUrlA("no scheme", 0, 0, &parts) && GetLastError() == ERROR_INTERNET_UNRECOGNIZED_SCHEME);
	size = sizeof text;
	CHECK(InternetCombineUrlA("http://h/a/b", "../c d", text, &size, 0) && !lstrcmpA(text, "http://h/c%20d"));
	CHECK(InternetTimeFromSystemTimeA(&time, INTERNET_RFC1123_FORMAT, text, sizeof text) && !lstrcmpA(text, "Tue, 22 Dec 2026 07:08:09 GMT"));
	CHECK(InternetTimeToSystemTimeA("Sunday, 06-Nov-94 08:49:37 GMT", &back, 0) && back.wYear == 1994 && back.wMonth == 11 && back.wDay == 6 && back.wSecond == 37);
	CHECK(InternetTimeToSystemTimeA("Sun Nov  6 08:49:37 1994", &back, 0) && back.wYear == 1994 && back.wHour == 8 && !back.wDayOfWeek);
	return 0;
}

int raven_entry(void)
{
	WSADATA data;
	WORD http, ftp;
	HINTERNET session;
	int failed;
	CHECK(!WSAStartup(MAKEWORD(2, 2), &data));
	http_listener = listen_on(&http);
	ftp_listener = listen_on(&ftp);
	slow_reached = CreateEventW(NULL, FALSE, FALSE, NULL);
	CHECK(http_listener != INVALID_SOCKET && ftp_listener != INVALID_SOCKET);
	CHECK(CreateThread(NULL, 0, serve_http, NULL, 0, NULL) && CreateThread(NULL, 0, serve_ftp, NULL, 0, NULL));
	session = InternetOpenA("raven-test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
	CHECK(session);
	failed = check_texts();
	if (!failed)
		failed = check_http(session, http);
	if (!failed)
		failed = check_proxy(http);
	if (!failed)
		failed = check_async(http);
	if (!failed)
		failed = check_ftp(session, ftp);
	InternetCloseHandle(session);
	return failed;
}
