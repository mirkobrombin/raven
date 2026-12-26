/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Closing a socket ends the calls in which other threads wait on it. */
#include <winsock2.h>
#include <windows.h>
#include <stdarg.h>

static struct {
	SOCKET socket;
	int way, answer, error;
} waiting;

static DWORD WINAPI wait_on(LPVOID nothing)
{
	(void)nothing;
	char room[16];
	struct sockaddr_in from;
	int size = sizeof from;
	WSABUF buffer = {sizeof room, room};
	DWORD got = 0, flags = 0;
	switch (waiting.way) {
	case 0:
		waiting.answer = recvfrom(waiting.socket, room, sizeof room, 0, (struct sockaddr *)&from, &size);
		break;
	case 1: case 2:
		waiting.answer = recv(waiting.socket, room, sizeof room, 0);
		break;
	case 3:
		waiting.answer = accept(waiting.socket, NULL, NULL) == INVALID_SOCKET ? -1 : 1;
		break;
	case 4:
		waiting.answer = WSARecv(waiting.socket, &buffer, 1, &got, &flags, NULL, NULL);
		break;
	}
	waiting.error = WSAGetLastError();
	return 0;
}

static void say(const char *format, ...)
{
	char text[128];
	DWORD done;
	va_list list;
	va_start(list, format);
	const int length = wvsprintfA(text, format, list);
	va_end(list);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, length, &done, NULL);
}

static SOCKET bound(int type)
{
	struct sockaddr_in own = {AF_INET};
	own.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	const SOCKET made = socket(AF_INET, type, 0);
	bind(made, (struct sockaddr *)&own, sizeof own);
	if (type == SOCK_STREAM)
		listen(made, 1);
	return made;
}

void raven_entry(void)
{
	WSADATA data;
	int failures = 0;
	WSAStartup(0x202, &data);
	for (int way = 0; way < 5; ++way) {
		SOCKET listener = INVALID_SOCKET, other = INVALID_SOCKET, used;
		if (way < 2 || way == 3) {
			used = bound(way == 3 ? SOCK_STREAM : SOCK_DGRAM);
		} else {
			struct sockaddr_in place;
			int size = sizeof place;
			listener = bound(SOCK_STREAM);
			getsockname(listener, (struct sockaddr *)&place, &size);
			used = socket(AF_INET, SOCK_STREAM, 0);
			connect(used, (struct sockaddr *)&place, sizeof place);
			other = accept(listener, NULL, NULL);
		}
		waiting.socket = used;
		waiting.way = way;
		waiting.answer = 77;
		const HANDLE thread = CreateThread(NULL, 0, wait_on, NULL, 0, NULL);
		Sleep(200);
		const int closed = closesocket(used);
		const DWORD ended = WaitForSingleObject(thread, 5000);
		say("way %d closed %d ended %d", way, closed, (int)ended);
		say(" answer %d error %d\n", waiting.answer, waiting.error);
		if (closed || ended || waiting.answer != -1 || waiting.error != (way == 2 || way == 4 ? WSAECONNABORTED : WSAEINTR))
			++failures;
		closesocket(listener);
		closesocket(other);
	}
	ExitProcess(failures);
}
