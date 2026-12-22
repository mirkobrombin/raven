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

/* ---- modems ---- */

BOOL WINAPI InternetAutodial(DWORD flags, HWND owner) { return has_route() ? TRUE : fail(ERROR_INTERNET_DISCONNECTED); }
BOOL WINAPI InternetAutodialHangup(DWORD reserved) { return TRUE; }
BOOL WINAPI InternetGoOnlineW(LPWSTR url, HWND owner, DWORD flags) { return InternetAutodial(flags, owner); }
BOOL WINAPI InternetGoOnlineA(LPSTR url, HWND owner, DWORD flags) { return InternetAutodial(flags, owner); }
BOOL WINAPI InternetGoOnline(LPSTR url, HWND owner, DWORD flags) { return InternetAutodial(flags, owner); }

static DWORD dial(DWORD_PTR *connection)
{
	if (!connection)
		return ERROR_INVALID_PARAMETER;
	*connection = 0;
	return ERROR_INTERNET_CANNOT_CONNECT;
}

DWORD WINAPI InternetDialW(HWND owner, LPWSTR name, DWORD flags, DWORD_PTR *connection, DWORD reserved) { return dial(connection); }
DWORD WINAPI InternetDialA(HWND owner, LPSTR name, DWORD flags, DWORD_PTR *connection, DWORD reserved) { return dial(connection); }

DWORD WINAPI InternetDial(HWND owner, LPSTR name, DWORD flags, DWORD *connection, DWORD reserved)
{
	DWORD_PTR none;
	if (connection)
		*connection = 0;
	return dial(connection ? &none : NULL);
}

DWORD WINAPI InternetHangUp(DWORD_PTR connection, DWORD reserved) { return ERROR_INVALID_HANDLE; }
BOOL WINAPI InternetSetDialStateW(LPCWSTR name, DWORD state, DWORD reserved) { return fail(ERROR_CALL_NOT_IMPLEMENTED); }
BOOL WINAPI InternetSetDialStateA(LPCSTR name, DWORD state, DWORD reserved) { return fail(ERROR_CALL_NOT_IMPLEMENTED); }
BOOL WINAPI InternetSetDialState(LPCSTR name, DWORD state, DWORD reserved) { return fail(ERROR_CALL_NOT_IMPLEMENTED); }

/* ---- what the user decided about the cookies of sites ---- */

static const WCHAR decisions[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\P3P\\History";

BOOL WINAPI InternetSetPerSiteCookieDecisionW(LPCWSTR host, DWORD decision)
{
	HKEY key, site;
	LONG error;
	if (!host || !host[0] || find_character(host, L'\\') || decision > COOKIE_STATE_REJECT)
		return fail(ERROR_INVALID_PARAMETER);
	error = RegCreateKeyExW(HKEY_CURRENT_USER, decisions, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL);
	if (error)
		return fail(error);
	if (decision == COOKIE_STATE_UNKNOWN) {
		RegDeleteKeyW(key, host);
	} else if (!(error = RegCreateKeyExW(key, host, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &site, NULL))) {
		error = RegSetValueExW(site, NULL, 0, REG_DWORD, (const BYTE *)&decision, sizeof decision);
		RegCloseKey(site);
	}
	RegCloseKey(key);
	return error ? fail(error) : TRUE;
}

BOOL WINAPI InternetSetPerSiteCookieDecisionA(LPCSTR host, DWORD decision)
{
	WCHAR *wide = widen(host);
	const BOOL done = InternetSetPerSiteCookieDecisionW(wide, decision);
	give_back(wide);
	return done;
}

BOOL WINAPI InternetGetPerSiteCookieDecisionW(LPCWSTR host, unsigned long *decision)
{
	DWORD size = sizeof *decision;
	HKEY key, site;
	LONG error;
	if (!host || !decision)
		return fail(ERROR_INVALID_PARAMETER);
	error = RegOpenKeyExW(HKEY_CURRENT_USER, decisions, 0, KEY_READ, &key);
	if (error)
		return fail(error);
	error = RegOpenKeyExW(key, host, 0, KEY_READ, &site);
	if (!error) {
		error = RegQueryValueExW(site, NULL, NULL, NULL, (BYTE *)decision, &size);
		RegCloseKey(site);
	}
	RegCloseKey(key);
	return error ? fail(error) : TRUE;
}

BOOL WINAPI InternetGetPerSiteCookieDecisionA(LPCSTR host, unsigned long *decision)
{
	WCHAR *wide = widen(host);
	const BOOL done = InternetGetPerSiteCookieDecisionW(wide, decision);
	give_back(wide);
	return done;
}
