/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* wtsapi32.dll: the sessions of a desktop machine, services apart in session 0 and the user at the console in the active one, the processes
 * in them and messages to the user. There are no remote sessions, so what belongs to one answers as a machine without them does. */
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <tlhelp32.h>
#include <lmcons.h>
#include <psapi.h>
/* The header leaves this one without the calling convention Windows gives it. */
#define WTSRegisterSessionNotificationEx header_WTSRegisterSessionNotificationEx
#include <wtsapi32.h>
#undef WTSRegisterSessionNotificationEx
#include <winsock.h>

#define EXPORT __declspec(dllexport)

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

static BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* Only this machine is there: a handle of another server is none. */
static BOOL here(HANDLE server)
{
	return !server || server == (HANDLE)WTS_CURRENT_SERVER || fail(ERROR_INVALID_HANDLE);
}

static DWORD active(void) { return WTSGetActiveConsoleSessionId(); }

static DWORD own_session(void)
{
	DWORD session = 0;
	ProcessIdToSessionId(GetCurrentProcessId(), &session);
	return session;
}

static char *narrow(const WCHAR *text, char *out, int room)
{
	WideCharToMultiByte(CP_ACP, 0, text, -1, out, room, NULL, NULL);
	return out;
}

static WCHAR *widened(const char *text, int length)
{
	const int count = text ? length : 0;
	WCHAR *const wide = LocalAlloc(LMEM_ZEROINIT, (count + 1) * sizeof *wide);
	if (wide && count)
		MultiByteToWideChar(CP_ACP, 0, text, count, wide, count);
	return wide;
}

/* ---- servers ---- */

/* The machine itself by any of its names; the calls that go to another one fail later, as they do on Windows. */
static HANDLE open_server(const WCHAR *name)
{
	WCHAR own[MAX_COMPUTERNAME_LENGTH + 1];
	DWORD room = ARRAYSIZE(own);
	if (!name || !*name || (GetComputerNameW(own, &room) && !lstrcmpiW(name, own)))
		return WTS_CURRENT_SERVER_HANDLE;
	return (HANDLE)(ULONG_PTR)0xBAAD0000;
}

EXPORT HANDLE WINAPI WTSOpenServerW(LPWSTR name) { return open_server(name); }
EXPORT HANDLE WINAPI WTSOpenServerExW(LPWSTR name) { return open_server(name); }

EXPORT HANDLE WINAPI WTSOpenServerA(LPSTR name)
{
	WCHAR *const wide = widened(name, name ? lstrlenA(name) : 0);
	const HANDLE server = open_server(wide);
	LocalFree(wide);
	return server;
}

EXPORT HANDLE WINAPI WTSOpenServerExA(LPSTR name) { return WTSOpenServerA(name); }
EXPORT void WINAPI WTSCloseServer(HANDLE server) {}

EXPORT BOOL WINAPI WTSEnumerateServersW(LPWSTR domain, DWORD reserved, DWORD version, PWTS_SERVER_INFOW *out, DWORD *count)
{
	return fail(ERROR_NO_BROWSER_SERVERS_FOUND);
}

EXPORT BOOL WINAPI WTSEnumerateServersA(LPSTR domain, DWORD reserved, DWORD version, PWTS_SERVER_INFOA *out, DWORD *count)
{
	return fail(ERROR_NO_BROWSER_SERVERS_FOUND);
}

/* ---- memory ---- */

EXPORT void WINAPI WTSFreeMemory(void *block) { LocalFree(block); }
