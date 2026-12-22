/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"
#include <iphlpapi.h>

/* Whether there is a way to the Internet, the functions for modems, which there are none of, and what the user decided about sites. */

#undef InternetGetConnectedStateEx
#undef InternetDial
#undef InternetGoOnline
#undef InternetSetDialState

/* A route to an address outside is a connection, whether or not anything answers there. */
static BOOL has_route(void)
{
	const u_long outside = htonl(0x08080808);
	DWORD index;
	return !GetBestInterface(outside, &index);
}

BOOL WINAPI InternetGetConnectedState(DWORD *flags, DWORD reserved)
{
	const BOOL connected = has_route();
	if (flags)
		*flags = connected ? INTERNET_CONNECTION_LAN | INTERNET_CONNECTION_CONFIGURED : INTERNET_CONNECTION_OFFLINE;
	SetLastError(connected ? ERROR_SUCCESS : ERROR_INTERNET_DISCONNECTED);
	return connected;
}

BOOL WINAPI InternetGetConnectedStateExW(DWORD *flags, LPWSTR name, DWORD room, DWORD reserved)
{
	const BOOL connected = InternetGetConnectedState(flags, 0);
	if (name && room)
		lstrcpynW(name, connected ? L"LAN Connection" : L"", room);
	return connected;
}

BOOL WINAPI InternetGetConnectedStateExA(DWORD *flags, LPSTR name, DWORD room, DWORD reserved)
{
	const BOOL connected = InternetGetConnectedState(flags, 0);
	if (name && room)
		lstrcpynA(name, connected ? "LAN Connection" : "", room);
	return connected;
}

BOOL WINAPI InternetGetConnectedStateEx(DWORD *flags, LPSTR name, DWORD room, DWORD reserved) { return InternetGetConnectedStateExA(flags, name, room, reserved); }

DWORD WINAPI InternetAttemptConnect(DWORD reserved) { return has_route() ? ERROR_SUCCESS : ERROR_INTERNET_DISCONNECTED; }

/* Without the flag the route is enough; with it the server has to take a connection. */
BOOL WINAPI InternetCheckConnectionW(LPCWSTR address, DWORD flags, DWORD reserved)
{
	ADDRINFOW hints = {0}, *found = NULL;
	struct text port = {0};
	struct url url;
	BOOL reached = FALSE;
	if (!has_route())
		return fail(ERROR_INTERNET_DISCONNECTED);
	if (!address)
		return flags & FLAG_ICC_FORCE_CONNECTION ? fail(ERROR_INVALID_PARAMETER) : TRUE;
	if (split_url(address, &url))
		return fail(ERROR_INTERNET_INVALID_URL);
	hints.ai_socktype = SOCK_STREAM;
	add_number(&port, url.port);
	if (GetAddrInfoW(url.host, port.data, &hints, &found))
		found = NULL;
	for (const ADDRINFOW *at = found; at && !reached; at = at->ai_next) {
		const SOCKET made = socket(at->ai_family, SOCK_STREAM, IPPROTO_TCP);
		struct timeval time = {5, 0};
		u_long nonblocking = 1;
		fd_set ready;
		if (made == INVALID_SOCKET)
			continue;
		ioctlsocket(made, FIONBIO, &nonblocking);
		FD_ZERO(&ready);
		FD_SET(made, &ready);
		reached = !connect(made, at->ai_addr, (int)at->ai_addrlen) ||
			(WSAGetLastError() == WSAEWOULDBLOCK && select(0, NULL, &ready, NULL, &time) > 0);
		closesocket(made);
	}
	if (found)
		FreeAddrInfoW(found);
	give_back(port.data);
	clear_url(&url);
	return reached ? TRUE : fail(ERROR_INTERNET_CANNOT_CONNECT);
}

BOOL WINAPI InternetCheckConnectionA(LPCSTR address, DWORD flags, DWORD reserved)
{
	WCHAR *wide = widen(address);
	const BOOL reached = InternetCheckConnectionW(wide, flags, reserved);
	const DWORD error = GetLastError();
	give_back(wide);
	SetLastError(error);
	return reached;
}
