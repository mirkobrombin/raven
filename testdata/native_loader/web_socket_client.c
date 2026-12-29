/* A WebSocket of WinHTTP against a server in a thread of the same program: the upgrade, whole and split messages both ways, a ping in the
 * middle of a message, the close from each side, and in the asynchronous mode a reading that waits while the program sends. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0602
#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <wincrypt.h>

static SOCKET listener;
static int server_failed;

static int receive_all(SOCKET peer, BYTE *out, int size)
{
	for (int have = 0; have < size;) {
		const int got = recv(peer, (char *)out + have, size - have, 0);
		if (got <= 0)
			return 0;
		have += got;
	}
	return 1;
}

/* One masked frame of the client, unmasked, with its first byte; -1 when the connection ends or the frame is not masked. */
static int read_frame(SOCKET peer, BYTE *data, int *size)
{
	BYTE head[2], length[2], mask[4];
	if (!receive_all(peer, head, 2) || !(head[1] & 0x80))
		return -1;
	*size = head[1] & 0x7f;
	if (*size == 126) {
		if (!receive_all(peer, length, 2))
			return -1;
		*size = length[0] << 8 | length[1];
	}
	if (!receive_all(peer, mask, 4) || !receive_all(peer, data, *size))
		return -1;
	for (int index = 0; index < *size; ++index)
		data[index] ^= mask[index % 4];
	return head[0];
}

static void send_frame(SOCKET peer, BYTE first, const void *data, int size)
{
	static BYTE frame[8192];
	int at = 0;
	frame[at++] = first;
	if (size < 126) {
		frame[at++] = (BYTE)size;
	} else {
		frame[at++] = 126;
		frame[at++] = (BYTE)(size >> 8);
		frame[at++] = (BYTE)size;
	}
	CopyMemory(frame + at, data, size);
	send(peer, (const char *)frame, at + size, 0);
}

/* The proof that the server read the key of the request. */
static BOOL prove(const char *request, char *out, DWORD size)
{
	static const char header[] = "Sec-WebSocket-Key: ", tail[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	const char *key = request;
	BYTE digest[20];
	char text[128];
	int length = 0;
	BCRYPT_ALG_HANDLE algorithm;
	BCRYPT_HASH_HANDLE hash;
	while (*key && CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, key, sizeof header - 1, header, sizeof header - 1) != CSTR_EQUAL)
		++key;
	if (!*key)
		return FALSE;
	for (key += sizeof header - 1; *key != '\r'; ++key)
		text[length++] = *key;
	CopyMemory(text + length, tail, sizeof tail - 1);
	length += sizeof tail - 1;
	if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA1_ALGORITHM, NULL, 0) || BCryptCreateHash(algorithm, &hash, NULL, 0, NULL, 0, 0) ||
		BCryptHashData(hash, (BYTE *)text, length, 0) || BCryptFinishHash(hash, digest, sizeof digest, 0))
		return FALSE;
	BCryptDestroyHash(hash);
	BCryptCloseAlgorithmProvider(algorithm, 0);
	return CryptBinaryToStringA(digest, sizeof digest, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out, &size);
}

/* Greets with a message in two frames and a ping between them, echoes the data it gets and answers a close. "bye" makes it close itself. */
static DWORD WINAPI serve(void *unused)
{
	static char request[4096], answer[512], proof[64];
	static BYTE data[4096];
	for (;;) {
		const SOCKET peer = accept(listener, NULL, NULL);
		int have = 0, first, size, ponged = 0;
		if (peer == INVALID_SOCKET)
			return 0;
		while (have < 4 || CompareStringA(LOCALE_INVARIANT, 0, request + have - 4, 4, "\r\n\r\n", 4) != CSTR_EQUAL) {
			const int got = recv(peer, request + have, sizeof request - 1 - have, 0);
			if (got <= 0)
				break;
			request[have += got] = 0;
		}
		if (!prove(request, proof, sizeof proof)) {
			server_failed = 1;
			closesocket(peer);
			continue;
		}
		wsprintfA(answer, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n"
			"Sec-WebSocket-Protocol: chat\r\n\r\n", proof);
		send(peer, answer, lstrlenA(answer), 0);
		send_frame(peer, 0x01, "Hel", 3);
		send_frame(peer, 0x89, "ping", 4);
		send_frame(peer, 0x80, "lo", 2);
		while ((first = read_frame(peer, data, &size)) >= 0) {
			if (first == 0x8a && size == 4 && data[0] == 'p') {
				ponged = 1;
			} else if (first == 0x81 && size == 3 && data[0] == 'b') {
				send_frame(peer, 0x88, "\x03\xe9gone", 6);
			} else if ((first & 0x0f) == 8) {
				if (size >= 2 && data[0] == 0x03 && data[1] == 0xe8)
					send_frame(peer, 0x88, data, size);
				break;
			} else {
				send_frame(peer, (BYTE)first, data, size);
			}
		}
		if (!ponged)
			server_failed = 2;
		shutdown(peer, SD_BOTH);
		closesocket(peer);
	}
}

/* Set when the head of an answer is there, which an asynchronous request says later. */
static HANDLE answered;

static HINTERNET open_socket(HINTERNET session, USHORT port, DWORD_PTR context)
{
	DWORD status = 0, size = sizeof status;
	WCHAR protocol[16];
	const HINTERNET connection = WinHttpConnect(session, L"127.0.0.1", port, 0);
	const HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", L"/chat", NULL, NULL, NULL, 0) : NULL;
	HINTERNET socket = NULL;
	if (request && WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0) && WinHttpSendRequest(request, NULL, 0, NULL, 0, 0, 0) &&
		WinHttpReceiveResponse(request, NULL) && (!answered || !WaitForSingleObject(answered, 5000)) &&
		WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL) && status == 101)
		socket = WinHttpWebSocketCompleteUpgrade(request, context);
	size = sizeof protocol;
	if (socket && (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, L"Sec-WebSocket-Protocol", protocol, &size, NULL) || lstrcmpW(protocol, L"chat"))) {
		WinHttpCloseHandle(socket);
		socket = NULL;
	}
	WinHttpCloseHandle(request);
	WinHttpCloseHandle(connection);
	return socket;
}

static int same_text(const char *left, const char *right, DWORD size)
{
	return CompareStringA(LOCALE_INVARIANT, 0, left, size, right, size) == CSTR_EQUAL;
}

static int synchronous(USHORT port)
{
	static char sent[1000];
	char buffer[4096];
	WINHTTP_WEB_SOCKET_BUFFER_TYPE kind;
	USHORT status = 0;
	DWORD got = 0, total = 0, consumed = 0;
	const HINTERNET session = WinHttpOpen(L"raven", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
	HINTERNET socket = open_socket(session, port, 0);
	if (!socket)
		return 1;
	if (WinHttpWebSocketQueryCloseStatus(socket, &status, buffer, sizeof buffer, &consumed) != ERROR_INVALID_OPERATION)
		return 2;
	/* The greeting, whose pieces may come one by one. */
	do {
		if (WinHttpWebSocketReceive(socket, buffer + total, sizeof buffer - total, &got, &kind))
			return 3;
		total += got;
	} while (kind == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE);
	if (kind != WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || total != 5 || !same_text(buffer, "Hello", 5))
		return 4;
	for (int index = 0; index < (int)sizeof sent; ++index)
		sent[index] = (char)(index * 7);
	if (WinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, sent, sizeof sent))
		return 5;
	/* A buffer smaller than the message gets it in parts, which are fragments until the last. */
	for (total = 0; total < sizeof sent; total += got) {
		if (WinHttpWebSocketReceive(socket, buffer + total, 300, &got, &kind) || !got)
			return 6;
		if (kind != (total + got == sizeof sent ? WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE : WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE))
			return 7;
	}
	for (int index = 0; index < (int)sizeof sent; ++index)
		if (buffer[index] != sent[index])
			return 8;
	if (WinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, "done", 4))
		return 9;
	if (WinHttpWebSocketQueryCloseStatus(socket, &status, buffer, sizeof buffer, &consumed) || status != 1000 || consumed != 4 || !same_text(buffer, "done", 4))
		return 10;
	if (WinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, "x", 1) != ERROR_INVALID_OPERATION)
		return 11;
	WinHttpCloseHandle(socket);
	/* The server closes this one. */
	if (!(socket = open_socket(session, port, 0)))
		return 12;
	if (WinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, "bye", 3))
		return 13;
	do {
		if (WinHttpWebSocketReceive(socket, buffer, sizeof buffer, &got, &kind))
			return 14;
	} while (kind != WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE);
	if (WinHttpWebSocketQueryCloseStatus(socket, &status, buffer, 1, &consumed) != ERROR_INSUFFICIENT_BUFFER || consumed != 4)
		return 15;
	if (WinHttpWebSocketQueryCloseStatus(socket, &status, buffer, sizeof buffer, &consumed) || status != 1001 || !same_text(buffer, "gone", 4))
		return 16;
	if (WinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 0))
		return 17;
	WinHttpCloseHandle(socket);
	WinHttpCloseHandle(session);
	return 0;
}

static HANDLE read_done, send_done, close_done, failed, gone;
static WINHTTP_WEB_SOCKET_STATUS read_status;
static WINHTTP_WEB_SOCKET_ASYNC_RESULT failure;
static DWORD read_thread;

static void CALLBACK changed(HINTERNET handle, DWORD_PTR context, DWORD status, void *information, DWORD length)
{
	if (status == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)
		SetEvent(answered);
	if (context != 77)
		return;
	switch (status) {
	case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
		read_status = *(WINHTTP_WEB_SOCKET_STATUS *)information;
		read_thread = GetCurrentThreadId();
		SetEvent(read_done);
		break;
	case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE: SetEvent(send_done); break;
	case WINHTTP_CALLBACK_STATUS_CLOSE_COMPLETE: SetEvent(close_done); break;
	case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
		if (length == sizeof failure)
			failure = *(WINHTTP_WEB_SOCKET_ASYNC_RESULT *)information;
		SetEvent(failed);
		break;
	case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING: SetEvent(gone); break;
	}
}

static int asynchronous(USHORT port)
{
	static char buffer[256];
	const HINTERNET session = WinHttpOpen(L"raven", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, WINHTTP_FLAG_ASYNC);
	HINTERNET socket;
	DWORD total = 0;
	answered = CreateEventW(NULL, FALSE, FALSE, NULL);
	read_done = CreateEventW(NULL, FALSE, FALSE, NULL);
	send_done = CreateEventW(NULL, FALSE, FALSE, NULL);
	close_done = CreateEventW(NULL, FALSE, FALSE, NULL);
	failed = CreateEventW(NULL, FALSE, FALSE, NULL);
	gone = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (WinHttpSetStatusCallback(session, changed, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
		return 1;
	if (!(socket = open_socket(session, port, 77)))
		return 2;
	do {
		if (WinHttpWebSocketReceive(socket, buffer + total, sizeof buffer - total, NULL, NULL) || WaitForSingleObject(read_done, 5000))
			return 3;
		total += read_status.dwBytesTransferred;
	} while (read_status.eBufferType == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE);
	if (total != 5 || !same_text(buffer, "Hello", 5) || read_thread == GetCurrentThreadId())
		return 4;
	/* Nothing arrives until something is sent, so this reading waits, and there is room for no other. */
	if (WinHttpWebSocketReceive(socket, buffer, sizeof buffer, NULL, NULL) || WaitForSingleObject(read_done, 100) != WAIT_TIMEOUT)
		return 5;
	if (WinHttpWebSocketReceive(socket, buffer, sizeof buffer, NULL, NULL) != ERROR_INVALID_OPERATION)
		return 6;
	if (WinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, "again", 5) || WaitForSingleObject(send_done, 5000))
		return 7;
	if (WaitForSingleObject(read_done, 5000) || read_status.dwBytesTransferred != 5 || !same_text(buffer, "again", 5) ||
		read_status.eBufferType != WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE)
		return 8;
	if (WinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 0) || WaitForSingleObject(close_done, 5000))
		return 9;
	WinHttpCloseHandle(socket);
	if (WaitForSingleObject(gone, 5000))
		return 10;
	/* A handle that closes ends the reading that waits on it. */
	if (!(socket = open_socket(session, port, 77)))
		return 11;
	for (total = 0; total < 5; total += read_status.dwBytesTransferred)
		if (WinHttpWebSocketReceive(socket, buffer, sizeof buffer, NULL, NULL) || WaitForSingleObject(read_done, 5000))
			return 12;
	if (WinHttpWebSocketReceive(socket, buffer, sizeof buffer, NULL, NULL))
		return 13;
	WinHttpCloseHandle(socket);
	if (WaitForSingleObject(gone, 5000))
		return 14;
	WinHttpCloseHandle(session);
	return 0;
}

int raven_entry(void)
{
	WSADATA data;
	struct sockaddr_in address = {0};
	int size = sizeof address, result;
	WSAStartup(MAKEWORD(2, 2), &data);
	listener = socket(AF_INET, SOCK_STREAM, 0);
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(listener, (struct sockaddr *)&address, sizeof address) || listen(listener, 4) || getsockname(listener, (struct sockaddr *)&address, &size))
		return 100;
	CloseHandle(CreateThread(NULL, 0, serve, NULL, 0, NULL));
	if ((result = synchronous(ntohs(address.sin_port))))
		return result;
	if ((result = asynchronous(ntohs(address.sin_port))))
		return 40 + result;
	return server_failed ? 90 + server_failed : 0;
}
