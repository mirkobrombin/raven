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

EXPORT BOOL WINAPI WTSFreeMemoryExW(WTS_TYPE_CLASS type, void *block, ULONG count)
{
	/* Everything these calls give out is one block. */
	if (type != WTSTypeProcessInfoLevel0 && type != WTSTypeProcessInfoLevel1 && type != WTSTypeSessionInfoLevel1)
		return fail(ERROR_INVALID_PARAMETER);
	LocalFree(block);
	return TRUE;
}

EXPORT BOOL WINAPI WTSFreeMemoryExA(WTS_TYPE_CLASS type, void *block, ULONG count) { return WTSFreeMemoryExW(type, block, count); }

/* ---- sessions ---- */

static const WCHAR *station(DWORD session) { return session ? L"Console" : L"Services"; }
static WTS_CONNECTSTATE_CLASS state(DWORD session) { return session ? WTSActive : WTSDisconnected; }

static BOOL list_sessions(HANDLE server, DWORD reserved, DWORD version, void **out, DWORD *count, BOOL wide)
{
	const DWORD sessions[] = {0, active()};
	if (!out || !count)
		return fail(ERROR_INVALID_PARAMETER);
	*out = NULL;
	*count = 0;
	if (reserved || version != 1)
		return fail(ERROR_INVALID_PARAMETER);
	if (!here(server))
		return FALSE;
	WTS_SESSION_INFOW *const found = LocalAlloc(LMEM_ZEROINIT, ARRAYSIZE(sessions) * (sizeof *found + 16 * sizeof(WCHAR)));
	if (!found)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	WCHAR *text = (WCHAR *)(found + ARRAYSIZE(sessions));
	for (int at = 0; at < ARRAYSIZE(sessions); ++at, text += 16) {
		found[at].SessionId = sessions[at];
		found[at].State = state(sessions[at]);
		found[at].pWinStationName = text;
		if (wide)
			lstrcpyW(text, station(sessions[at]));
		else
			narrow(station(sessions[at]), (char *)text, 16);
	}
	*out = found;
	*count = ARRAYSIZE(sessions);
	return TRUE;
}

EXPORT BOOL WINAPI WTSEnumerateSessionsW(HANDLE server, DWORD reserved, DWORD version, PWTS_SESSION_INFOW *out, DWORD *count)
{
	return list_sessions(server, reserved, version, (void **)out, count, TRUE);
}

EXPORT BOOL WINAPI WTSEnumerateSessionsA(HANDLE server, DWORD reserved, DWORD version, PWTS_SESSION_INFOA *out, DWORD *count)
{
	return list_sessions(server, reserved, version, (void **)out, count, FALSE);
}

/* The names of whom a session belongs to: nobody for the one of services. */
static void whose(DWORD session, WCHAR *user, WCHAR *domain)
{
	DWORD user_room = UNLEN + 1, domain_room = MAX_COMPUTERNAME_LENGTH + 1;
	*user = *domain = 0;
	if (session) {
		GetUserNameW(user, &user_room);
		GetComputerNameW(domain, &domain_room);
	}
}

static BOOL list_sessions_more(HANDLE server, DWORD *level, DWORD filter, void **out, DWORD *count, BOOL wide)
{
	const DWORD sessions[] = {0, active()};
	const int room = UNLEN + 1;
	if (!level || !out || !count || filter)
		return fail(ERROR_INVALID_PARAMETER);
	if (*level != 1) {
		*level = 1;
		return fail(ERROR_INVALID_LEVEL);
	}
	if (!here(server))
		return FALSE;
	WTS_SESSION_INFO_1W *const found = LocalAlloc(LMEM_ZEROINIT, ARRAYSIZE(sessions) * (sizeof *found + 4 * room * sizeof(WCHAR)));
	if (!found)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	WCHAR *text = (WCHAR *)(found + ARRAYSIZE(sessions));
	for (int at = 0; at < ARRAYSIZE(sessions); ++at, text += 4 * room) {
		WCHAR user[UNLEN + 1], domain[UNLEN + 1];
		const WCHAR *const values[] = {station(sessions[at]), NULL, sessions[at] ? user : NULL, sessions[at] ? domain : NULL};
		WCHAR **const places[] = {&found[at].pSessionName, &found[at].pHostName, &found[at].pUserName, &found[at].pDomainName};
		whose(sessions[at], user, domain);
		found[at].State = state(sessions[at]);
		found[at].SessionId = sessions[at];
		/* The machine a session comes from is told of remote ones alone. */
		for (int which = 0; which < 4; ++which) {
			if (!values[which])
				continue;
			*places[which] = text + which * room;
			if (wide)
				lstrcpyW(*places[which], values[which]);
			else
				narrow(values[which], (char *)*places[which], room);
		}
	}
	*out = found;
	*count = ARRAYSIZE(sessions);
	return TRUE;
}

EXPORT BOOL WINAPI WTSEnumerateSessionsExW(HANDLE server, DWORD *level, DWORD filter, PWTS_SESSION_INFO_1W *out, DWORD *count)
{
	return list_sessions_more(server, level, filter, (void **)out, count, TRUE);
}

EXPORT BOOL WINAPI WTSEnumerateSessionsExA(HANDLE server, DWORD *level, DWORD filter, PWTS_SESSION_INFO_1A *out, DWORD *count)
{
	return list_sessions_more(server, level, filter, (void **)out, count, FALSE);
}

/* The time in the units of the calls, a hundred nanoseconds each since 1601. */
static LARGE_INTEGER now(void)
{
	FILETIME time;
	LARGE_INTEGER value;
	GetSystemTimeAsFileTime(&time);
	value.LowPart = time.dwLowDateTime;
	value.HighPart = time.dwHighDateTime;
	return value;
}

static LARGE_INTEGER logged_on(void)
{
	LARGE_INTEGER value = now();
	value.QuadPart -= (LONGLONG)GetTickCount64() * 10000;
	return value;
}

/* What is asked for as text goes in with its words, everything else as it is. */
static BOOL give(void **out, DWORD *size, const void *data, DWORD bytes, BOOL text, BOOL wide)
{
	void *const block = LocalAlloc(LMEM_ZEROINIT, bytes ? bytes : sizeof(WCHAR));
	if (!block)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	if (text && !wide)
		*size = WideCharToMultiByte(CP_ACP, 0, data, -1, block, bytes, NULL, NULL);
	else
		CopyMemory(block, data, *size = bytes);
	*out = block;
	return TRUE;
}

static BOOL give_text(void **out, DWORD *size, const WCHAR *text, BOOL wide)
{
	return give(out, size, text, (lstrlenW(text) + 1) * sizeof *text, TRUE, wide);
}

#define COPY_NAME(to, from) (wide ? (void)lstrcpynW((WCHAR *)(to), from, ARRAYSIZE(to)) : (void)narrow(from, (char *)(to), ARRAYSIZE(to)))

static BOOL query(HANDLE server, DWORD session, WTS_INFO_CLASS kind, void **out, DWORD *size, BOOL wide)
{
	WCHAR user[UNLEN + 1], domain[UNLEN + 1];
	if (!out || !size)
		return fail(ERROR_INVALID_USER_BUFFER);
	*out = NULL;
	*size = 0;
	if (!here(server))
		return FALSE;
	if (session == WTS_CURRENT_SESSION)
		session = own_session();
	if (session && session != active())
		return fail(ERROR_FILE_NOT_FOUND);
	whose(session, user, domain);
	switch ((int)kind) {
	case WTSInitialProgram: case WTSApplicationName: case WTSWorkingDirectory: case WTSOEMId: case WTSClientName: case WTSClientDirectory:
		return give_text(out, size, L"", wide);
	case WTSSessionId:
		return give(out, size, &session, sizeof session, FALSE, wide);
	case WTSUserName:
		return give_text(out, size, user, wide);
	case WTSWinStationName:
		return give_text(out, size, station(session), wide);
	case WTSDomainName:
		return give_text(out, size, domain, wide);
	case WTSConnectState: {
		const WTS_CONNECTSTATE_CLASS connected = state(session);
		return give(out, size, &connected, sizeof connected, FALSE, wide);
	}
	case WTSClientBuildNumber: case WTSClientHardwareId: {
		const ULONG none = 0;
		return give(out, size, &none, sizeof none, FALSE, wide);
	}
	case WTSClientProductId: case WTSClientProtocolType: {
		const USHORT console = 0;
		return give(out, size, &console, sizeof console, FALSE, wide);
	}
	case WTSClientAddress: {
		const WTS_CLIENT_ADDRESS address = {AF_UNSPEC};
		return give(out, size, &address, sizeof address, FALSE, wide);
	}
	case WTSClientDisplay: {
		const WTS_CLIENT_DISPLAY display = {0};
		return give(out, size, &display, sizeof display, FALSE, wide);
	}
	case WTSIsRemoteSession: {
		const BYTE remote = 0;
		return give(out, size, &remote, sizeof remote, FALSE, wide);
	}
	case WTSSessionInfo:
		if (wide) {
			WTSINFOW info = {state(session), session};
			COPY_NAME(info.WinStationName, station(session));
			COPY_NAME(info.UserName, user);
			COPY_NAME(info.Domain, domain);
			info.LogonTime = logged_on();
			info.CurrentTime = now();
			return give(out, size, &info, sizeof info, FALSE, wide);
		} else {
			WTSINFOA info = {state(session), session};
			COPY_NAME(info.WinStationName, station(session));
			COPY_NAME(info.UserName, user);
			COPY_NAME(info.Domain, domain);
			info.LogonTime = logged_on();
			info.CurrentTime = now();
			return give(out, size, &info, sizeof info, FALSE, wide);
		}
	case WTSSessionInfoEx:
		if (wide) {
			WTSINFOEXW info = {1};
			WTSINFOEX_LEVEL1_W *const one = &info.Data.WTSInfoExLevel1;
			one->SessionId = session;
			one->SessionState = state(session);
			one->SessionFlags = session ? WTS_SESSIONSTATE_UNLOCK : (LONG)WTS_SESSIONSTATE_UNKNOWN;
			COPY_NAME(one->WinStationName, station(session));
			COPY_NAME(one->UserName, user);
			COPY_NAME(one->DomainName, domain);
			one->LogonTime = logged_on();
			one->CurrentTime = now();
			return give(out, size, &info, sizeof info, FALSE, wide);
		} else {
			WTSINFOEXA info = {1};
			WTSINFOEX_LEVEL1_A *const one = &info.Data.WTSInfoExLevel1;
			one->SessionId = session;
			one->SessionState = state(session);
			one->SessionFlags = session ? WTS_SESSIONSTATE_UNLOCK : (LONG)WTS_SESSIONSTATE_UNKNOWN;
			COPY_NAME(one->WinStationName, station(session));
			COPY_NAME(one->UserName, user);
			COPY_NAME(one->DomainName, domain);
			one->LogonTime = logged_on();
			one->CurrentTime = now();
			return give(out, size, &info, sizeof info, FALSE, wide);
		}
	case WTSClientInfo:
		if (wide) {
			const WTSCLIENTW client = {{0}};
			return give(out, size, &client, sizeof client, FALSE, wide);
		} else {
			const WTSCLIENTA client = {{0}};
			return give(out, size, &client, sizeof client, FALSE, wide);
		}
	case WTSConfigInfo:
		if (wide) {
			WTSCONFIGINFOW info = {1};
			COPY_NAME(info.LogonUserName, user);
			COPY_NAME(info.LogonDomain, domain);
			return give(out, size, &info, sizeof info, FALSE, wide);
		} else {
			WTSCONFIGINFOA info = {1};
			COPY_NAME(info.LogonUserName, user);
			COPY_NAME(info.LogonDomain, domain);
			return give(out, size, &info, sizeof info, FALSE, wide);
		}
	case WTSIdleTime: case WTSLogonTime: case WTSIncomingBytes: case WTSOutgoingBytes: case WTSIncomingFrames: case WTSOutgoingFrames:
	case WTSValidationInfo: case WTSSessionAddressV4:
		return fail(ERROR_NOT_SUPPORTED);
	default:
		return fail(ERROR_INVALID_PARAMETER);
	}
}

EXPORT BOOL WINAPI WTSQuerySessionInformationW(HANDLE server, DWORD session, WTS_INFO_CLASS kind, LPWSTR *out, DWORD *size)
{
	return query(server, session, kind, (void **)out, size, TRUE);
}

EXPORT BOOL WINAPI WTSQuerySessionInformationA(HANDLE server, DWORD session, WTS_INFO_CLASS kind, LPSTR *out, DWORD *size)
{
	return query(server, session, kind, (void **)out, size, FALSE);
}

EXPORT BOOL WINAPI WTSQueryUserToken(ULONG session, HANDLE *token)
{
	HANDLE own;
	if (!token)
		return fail(ERROR_INVALID_PARAMETER);
	*token = NULL;
	if (session != active())
		return fail(session ? ERROR_CTX_WINSTATION_NOT_FOUND : ERROR_NO_TOKEN);
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own))
		return FALSE;
	const BOOL made = DuplicateTokenEx(own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, token);
	CloseHandle(own);
	return made;
}

EXPORT BOOL WINAPI WTSLogoffSession(HANDLE server, DWORD session, BOOL wait)
{
	return here(server) && (session == WTS_CURRENT_SESSION || session == own_session() ? ExitWindowsEx(EWX_LOGOFF, 0) : fail(ERROR_FILE_NOT_FOUND));
}

EXPORT BOOL WINAPI WTSShutdownSystem(HANDLE server, DWORD how)
{
	const UINT kinds[] = {EWX_LOGOFF, EWX_SHUTDOWN, EWX_REBOOT, EWX_POWEROFF};
	for (int at = 3; here(server) && at >= 0; --at)
		if (how & 1 << at)
			return ExitWindowsEx(kinds[at], 0);
	return !how;
}

/* The console's session is not one that can be left or taken from elsewhere. */
EXPORT BOOL WINAPI WTSDisconnectSession(HANDLE server, DWORD session, BOOL wait) { return fail(ERROR_NOT_SUPPORTED); }
EXPORT BOOL WINAPI WTSConnectSessionW(ULONG session, ULONG target, PWSTR password, BOOL wait) { return fail(ERROR_CTX_WINSTATION_NOT_FOUND); }
EXPORT BOOL WINAPI WTSConnectSessionA(ULONG session, ULONG target, PSTR password, BOOL wait) { return fail(ERROR_CTX_WINSTATION_NOT_FOUND); }
EXPORT BOOL WINAPI WTSStartRemoteControlSessionW(LPWSTR server, ULONG session, BYTE key, USHORT modifiers) { return fail(ERROR_NOT_SUPPORTED); }
EXPORT BOOL WINAPI WTSStartRemoteControlSessionA(LPSTR server, ULONG session, BYTE key, USHORT modifiers) { return fail(ERROR_NOT_SUPPORTED); }
EXPORT BOOL WINAPI WTSStopRemoteControlSession(ULONG session) { return fail(ERROR_NOT_SUPPORTED); }
EXPORT BOOL WINAPI WTSEnableChildSessions(BOOL enable) { return !enable || fail(ERROR_NOT_SUPPORTED); }

EXPORT BOOL WINAPI WTSIsChildSessionsEnabled(BOOL *enabled)
{
	if (!enabled)
		return fail(ERROR_INVALID_PARAMETER);
	*enabled = FALSE;
	return TRUE;
}

EXPORT BOOL WINAPI WTSGetChildSessionId(ULONG *session) { return fail(ERROR_NOT_FOUND); }

/* Sessions stay as they are: the wait ends only when it is called off, which this thread cannot do to itself. */
EXPORT BOOL WINAPI WTSWaitSystemEvent(HANDLE server, DWORD mask, DWORD *events)
{
	if (!events)
		return fail(ERROR_INVALID_PARAMETER);
	*events = WTS_EVENT_NONE;
	if (!here(server))
		return FALSE;
	if (mask & WTS_EVENT_FLUSH)
		return TRUE;
	while (SleepEx(INFINITE, TRUE) == WAIT_IO_COMPLETION)
		;
	return FALSE;
}

/* A window is told of locks and changes of session when there are any. */
EXPORT BOOL WINAPI WTSRegisterSessionNotification(HWND window, DWORD flags)
{
	return IsWindow(window) ? flags <= NOTIFY_FOR_ALL_SESSIONS || fail(ERROR_INVALID_PARAMETER) : fail(ERROR_INVALID_WINDOW_HANDLE);
}

EXPORT BOOL WINAPI WTSUnRegisterSessionNotification(HWND window) { return IsWindow(window) || fail(ERROR_INVALID_WINDOW_HANDLE); }
EXPORT BOOL WINAPI WTSRegisterSessionNotificationEx(HANDLE server, HWND window, DWORD flags) { return here(server) && WTSRegisterSessionNotification(window, flags); }
EXPORT BOOL WINAPI WTSUnRegisterSessionNotificationEx(HANDLE server, HWND window) { return here(server) && WTSUnRegisterSessionNotification(window); }

/* ---- processes ---- */

static DWORD user_of(DWORD process, BYTE *sid, DWORD room)
{
	BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
	const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
	HANDLE token;
	DWORD size = 0;
	if (handle && OpenProcessToken(handle, TOKEN_QUERY, &token)) {
		if (GetTokenInformation(token, TokenUser, user, sizeof user, &size) && CopySid(room, sid, ((TOKEN_USER *)user)->User.Sid))
			size = GetLengthSid(sid);
		else
			size = 0;
		CloseHandle(token);
	}
	if (handle)
		CloseHandle(handle);
	return size;
}

/* WTS_PROCESS_INFO_EXW, which the headers lack. */
typedef struct {
	DWORD SessionId, ProcessId;
	WCHAR *pProcessName;
	PSID pUserSid;
	DWORD NumberOfThreads, HandleCount, PagefileUsage, PeakPagefileUsage, WorkingSetSize, PeakWorkingSetSize;
	LARGE_INTEGER UserTime, KernelTime;
} ProcessDetails;

/* The records first and then the names and identifiers they point to. */
static BOOL list_processes(HANDLE server, DWORD session, BOOL more, void **out, DWORD *count, BOOL wide)
{
	const DWORD record = more ? sizeof(ProcessDetails) : sizeof(WTS_PROCESS_INFOW), tail = MAX_PATH * sizeof(WCHAR) + SECURITY_MAX_SID_SIZE + 4;
	PROCESSENTRY32W entry = {sizeof entry};
	DWORD total = 0, room = 0;
	BYTE *block = NULL;
	*out = NULL;
	*count = 0;
	if (!here(server))
		return FALSE;
	const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
		return FALSE;
	for (BOOL more_left = Process32FirstW(snapshot, &entry); more_left; more_left = Process32NextW(snapshot, &entry))
		++room;
	block = LocalAlloc(LMEM_ZEROINIT, (room + 1) * (record + tail));
	entry.dwSize = sizeof entry;
	for (BOOL left = block && Process32FirstW(snapshot, &entry); left && total < room; left = Process32NextW(snapshot, &entry)) {
		/* The first members are the same in both records. */
		WTS_PROCESS_INFOW *const info = (WTS_PROCESS_INFOW *)(block + total * record);
		BYTE *const text = block + room * record + total * tail, *const sid = text + MAX_PATH * sizeof(WCHAR);
		DWORD in = 0;
		ProcessIdToSessionId(entry.th32ProcessID, &in);
		if (session != WTS_ANY_SESSION && session != in)
			continue;
		info->SessionId = in;
		info->ProcessId = entry.th32ProcessID;
		info->pProcessName = (WCHAR *)text;
		if (wide)
			lstrcpynW((WCHAR *)text, entry.szExeFile, MAX_PATH);
		else
			narrow(entry.szExeFile, (char *)text, MAX_PATH * sizeof(WCHAR));
		info->pUserSid = user_of(entry.th32ProcessID, sid, SECURITY_MAX_SID_SIZE) ? sid : NULL;
		if (more) {
			ProcessDetails *const full = (ProcessDetails *)info;
			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
			PROCESS_MEMORY_COUNTERS memory = {sizeof memory};
			FILETIME made, ended, kernel, user;
			full->NumberOfThreads = entry.cntThreads;
			if (process) {
				GetProcessHandleCount(process, &full->HandleCount);
				if (K32GetProcessMemoryInfo(process, &memory, sizeof memory)) {
					full->PagefileUsage = memory.PagefileUsage;
					full->PeakPagefileUsage = memory.PeakPagefileUsage;
					full->WorkingSetSize = memory.WorkingSetSize;
					full->PeakWorkingSetSize = memory.PeakWorkingSetSize;
				}
				if (GetProcessTimes(process, &made, &ended, &kernel, &user)) {
					full->UserTime.LowPart = user.dwLowDateTime;
					full->UserTime.HighPart = user.dwHighDateTime;
					full->KernelTime.LowPart = kernel.dwLowDateTime;
					full->KernelTime.HighPart = kernel.dwHighDateTime;
				}
				CloseHandle(process);
			}
		}
		++total;
	}
	CloseHandle(snapshot);
	if (!block)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	*out = block;
	*count = total;
	return TRUE;
}

EXPORT BOOL WINAPI WTSEnumerateProcessesW(HANDLE server, DWORD reserved, DWORD version, PWTS_PROCESS_INFOW *out, DWORD *count)
{
	return !out || !count || reserved || version != 1 ? fail(ERROR_INVALID_PARAMETER) : list_processes(server, WTS_ANY_SESSION, FALSE, (void **)out, count, TRUE);
}

EXPORT BOOL WINAPI WTSEnumerateProcessesA(HANDLE server, DWORD reserved, DWORD version, PWTS_PROCESS_INFOA *out, DWORD *count)
{
	return !out || !count || reserved || version != 1 ? fail(ERROR_INVALID_PARAMETER) : list_processes(server, WTS_ANY_SESSION, FALSE, (void **)out, count, FALSE);
}

static BOOL list_more(HANDLE server, DWORD *level, DWORD session, void **out, DWORD *count, BOOL wide)
{
	if (!level || !out || !count)
		return fail(ERROR_INVALID_PARAMETER);
	if (*level > 1)
		return fail(ERROR_INVALID_LEVEL);
	if (session == WTS_CURRENT_SESSION)
		session = own_session();
	return list_processes(server, session, *level == 1, out, count, wide);
}

EXPORT BOOL WINAPI WTSEnumerateProcessesExW(HANDLE server, DWORD *level, DWORD session, LPWSTR *out, DWORD *count)
{
	return list_more(server, level, session, (void **)out, count, TRUE);
}

EXPORT BOOL WINAPI WTSEnumerateProcessesExA(HANDLE server, DWORD *level, DWORD session, LPSTR *out, DWORD *count)
{
	return list_more(server, level, session, (void **)out, count, FALSE);
}

EXPORT BOOL WINAPI WTSTerminateProcess(HANDLE server, DWORD process, DWORD code)
{
	if (!here(server))
		return FALSE;
	const HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, process);
	const BOOL ended = handle && TerminateProcess(handle, code);
	if (handle)
		CloseHandle(handle);
	return ended;
}

/* ---- messages to the user ---- */

typedef struct {
	WCHAR *title, *text;
	DWORD style, seconds;
} Message;

int WINAPI MessageBoxTimeoutW(HWND owner, LPCWSTR text, LPCWSTR caption, UINT kind, WORD language, DWORD milliseconds);

static DWORD WINAPI show(void *data)
{
	Message *const message = data;
	const int answer = MessageBoxTimeoutW(NULL, message->text, message->title, message->style | MB_SETFOREGROUND, 0, message->seconds ? message->seconds * 1000 : INFINITE);
	LocalFree(message->title);
	LocalFree(message->text);
	LocalFree(message);
	return answer;
}

/* The words given are counted in bytes. A caller that does not wait learns only that the message was sent. */
static BOOL tell(HANDLE server, DWORD session, WCHAR *title, WCHAR *text, DWORD style, DWORD seconds, DWORD *answer, BOOL wait)
{
	Message *const message = LocalAlloc(LMEM_ZEROINIT, sizeof *message);
	if (session == WTS_CURRENT_SESSION)
		session = own_session();
	if (!message || !title || !text || !answer || !here(server) || session != active()) {
		if (!answer)
			SetLastError(ERROR_INVALID_PARAMETER);
		else if (session != active())
			SetLastError(ERROR_FILE_NOT_FOUND);
		LocalFree(title);
		LocalFree(text);
		LocalFree(message);
		return FALSE;
	}
	message->title = title;
	message->text = text;
	message->style = style;
	message->seconds = seconds;
	if (wait) {
		*answer = show(message);
		return TRUE;
	}
	const HANDLE thread = CreateThread(NULL, 0, show, message, 0, NULL);
	*answer = IDASYNC;
	if (thread)
		CloseHandle(thread);
	return thread != NULL;
}

static WCHAR *counted(const WCHAR *text, DWORD bytes)
{
	WCHAR *const copy = text ? LocalAlloc(LMEM_ZEROINIT, bytes + 2 * sizeof *copy) : NULL;
	if (copy)
		CopyMemory(copy, text, bytes);
	return copy;
}

EXPORT BOOL WINAPI WTSSendMessageW(HANDLE server, DWORD session, LPWSTR title, DWORD title_size, LPWSTR text, DWORD size, DWORD style, DWORD seconds, DWORD *answer, BOOL wait)
{
	return tell(server, session, counted(title, title_size), counted(text, size), style, seconds, answer, wait);
}

EXPORT BOOL WINAPI WTSSendMessageA(HANDLE server, DWORD session, LPSTR title, DWORD title_size, LPSTR text, DWORD size, DWORD style, DWORD seconds, DWORD *answer, BOOL wait)
{
	return tell(server, session, title ? widened(title, title_size) : NULL, text ? widened(text, size) : NULL, style, seconds, answer, wait);
}

/* ---- what only a remote session has ---- */

EXPORT BOOL WINAPI WTSQueryUserConfigW(LPWSTR server, LPWSTR user, WTS_CONFIG_CLASS kind, LPWSTR *out, DWORD *size) { return fail(ERROR_NOT_SUPPORTED); }
EXPORT BOOL WINAPI WTSQueryUserConfigA(LPSTR server, LPSTR user, WTS_CONFIG_CLASS kind, LPSTR *out, DWORD *size) { return fail(ERROR_NOT_SUPPORTED); }
EXPORT BOOL WINAPI WTSSetUserConfigW(LPWSTR server, LPWSTR user, WTS_CONFIG_CLASS kind, LPWSTR data, DWORD size) { return fail(ERROR_NOT_SUPPORTED); }
EXPORT BOOL WINAPI WTSSetUserConfigA(LPSTR server, LPSTR user, WTS_CONFIG_CLASS kind, LPSTR data, DWORD size) { return fail(ERROR_NOT_SUPPORTED); }

EXPORT HANDLE WINAPI WTSVirtualChannelOpen(HANDLE server, DWORD session, LPSTR name)
{
	fail(name ? ERROR_INVALID_FUNCTION : ERROR_INVALID_PARAMETER);
	return NULL;
}

EXPORT HANDLE WINAPI WTSVirtualChannelOpenEx(DWORD session, LPSTR name, DWORD flags) { return WTSVirtualChannelOpen(NULL, session, name); }
EXPORT BOOL WINAPI WTSVirtualChannelClose(HANDLE channel) { return fail(ERROR_INVALID_HANDLE); }
EXPORT BOOL WINAPI WTSVirtualChannelRead(HANDLE channel, ULONG wait, PCHAR data, ULONG size, PULONG got) { return fail(ERROR_INVALID_HANDLE); }
EXPORT BOOL WINAPI WTSVirtualChannelWrite(HANDLE channel, PCHAR data, ULONG size, PULONG written) { return fail(ERROR_INVALID_HANDLE); }
EXPORT BOOL WINAPI WTSVirtualChannelPurgeInput(HANDLE channel) { return fail(ERROR_INVALID_HANDLE); }
EXPORT BOOL WINAPI WTSVirtualChannelPurgeOutput(HANDLE channel) { return fail(ERROR_INVALID_HANDLE); }
EXPORT BOOL WINAPI WTSVirtualChannelQuery(HANDLE channel, WTS_VIRTUAL_CLASS kind, void **out, DWORD *size) { return fail(ERROR_INVALID_HANDLE); }
