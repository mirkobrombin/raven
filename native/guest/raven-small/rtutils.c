/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* rtutils.dll: the traces of the routing services, which a program turns on in the registry, and their messages in the event log. */
#include <windows.h>
#include <stdarg.h>

#define EXPORT __declspec(dllexport)
#define TRACE_FILE 1
#define TRACE_CONSOLE 2
#define INVALID_TRACE 0xFFFFFFFF
#define NO_STAMP 1
#define TRACERS 64
#define LINE 1200

static struct {
	WCHAR name[64];
	HANDLE file, console;
	BOOL used;
} tracers[TRACERS];

static CRITICAL_SECTION guard;

static DWORD setting(HKEY key, const WCHAR *name)
{
	DWORD value = 0, size = sizeof value;
	return RegGetValueW(key, NULL, name, RRF_RT_REG_DWORD, NULL, &value, &size) ? 0 : value;
}

/* A program's settings under Tracing, made with everything off the first time it registers. */
static void read_settings(DWORD id, DWORD flags)
{
	static const DWORD off = 0;
	WCHAR path[MAX_PATH] = L"SOFTWARE\\Microsoft\\Tracing\\", folder[MAX_PATH];
	DWORD size = sizeof folder, made;
	HKEY key;
	lstrcatW(path, tracers[id].name);
	if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, &made))
		return;
	if (made == REG_CREATED_NEW_KEY) {
		RegSetValueExW(key, L"EnableFileTracing", 0, REG_DWORD, (const BYTE *)&off, sizeof off);
		RegSetValueExW(key, L"EnableConsoleTracing", 0, REG_DWORD, (const BYTE *)&off, sizeof off);
		RegSetValueExW(key, L"FileDirectory", 0, REG_EXPAND_SZ, (const BYTE *)L"%windir%\\tracing", sizeof L"%windir%\\tracing");
	}
	if ((flags & TRACE_CONSOLE) || setting(key, L"EnableConsoleTracing"))
		tracers[id].console = GetStdHandle(STD_OUTPUT_HANDLE);
	if (((flags & TRACE_FILE) || setting(key, L"EnableFileTracing")) &&
		!RegGetValueW(key, NULL, L"FileDirectory", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, folder, &size)) {
		CreateDirectoryW(folder, NULL);
		if (lstrlenW(folder) + lstrlenW(tracers[id].name) + 6 < MAX_PATH) {
			lstrcatW(folder, L"\\");
			lstrcatW(folder, tracers[id].name);
			lstrcatW(folder, L".LOG");
			tracers[id].file = CreateFileW(folder, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
			if (tracers[id].file == INVALID_HANDLE_VALUE)
				tracers[id].file = NULL;
		}
	}
	RegCloseKey(key);
}

EXPORT DWORD WINAPI TraceRegisterExW(LPCWSTR name, DWORD flags)
{
	DWORD id = INVALID_TRACE;
	if (!name || !*name || lstrlenW(name) >= (int)ARRAYSIZE(tracers[0].name))
		return id;
	EnterCriticalSection(&guard);
	for (DWORD index = 0; index < TRACERS && id == INVALID_TRACE; ++index)
		if (!tracers[index].used) {
			tracers[index].used = TRUE;
			tracers[index].file = tracers[index].console = NULL;
			lstrcpyW(tracers[index].name, name);
			read_settings(id = index, flags);
		}
	LeaveCriticalSection(&guard);
	return id;
}

EXPORT DWORD WINAPI TraceRegisterExA(LPCSTR name, DWORD flags)
{
	WCHAR wide[64];
	return name && MultiByteToWideChar(CP_ACP, 0, name, -1, wide, ARRAYSIZE(wide)) ? TraceRegisterExW(wide, flags) : INVALID_TRACE;
}

EXPORT DWORD WINAPI TraceDeregisterExW(DWORD id, DWORD flags)
{
	DWORD status = ERROR_INVALID_PARAMETER;
	EnterCriticalSection(&guard);
	if (id < TRACERS && tracers[id].used) {
		if (tracers[id].file)
			CloseHandle(tracers[id].file);
		tracers[id].used = FALSE;
		status = ERROR_SUCCESS;
	}
	LeaveCriticalSection(&guard);
	return status;
}

EXPORT DWORD WINAPI TraceDeregisterExA(DWORD id, DWORD flags) { return TraceDeregisterExW(id, flags); }
EXPORT DWORD WINAPI TraceDeregisterW(DWORD id) { return TraceDeregisterExW(id, 0); }
EXPORT DWORD WINAPI TraceDeregisterA(DWORD id) { return TraceDeregisterExW(id, 0); }

EXPORT DWORD WINAPI TraceGetConsoleW(DWORD id, HANDLE *console)
{
	if (!console || id >= TRACERS || !tracers[id].used)
		return ERROR_INVALID_PARAMETER;
	*console = tracers[id].console;
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI TraceGetConsoleA(DWORD id, HANDLE *console) { return TraceGetConsoleW(id, console); }

/* Writes a line where the program's traces go; gives the characters of it. */
static DWORD put(DWORD id, DWORD flags, const char *text)
{
	char line[LINE + 64];
	int length = 0;
	DWORD done;
	if (id >= TRACERS || !tracers[id].used || (!tracers[id].file && !tracers[id].console))
		return 0;
	if (!(flags & NO_STAMP)) {
		SYSTEMTIME now;
		GetLocalTime(&now);
		length = wsprintfA(line, "[%lu] %02u-%02u %02u:%02u:%02u:%03u: ", GetCurrentThreadId(), now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
			now.wMilliseconds);
	}
	lstrcpynA(line + length, text, LINE);
	length = lstrlenA(line);
	if (tracers[id].file)
		WriteFile(tracers[id].file, line, length, &done, NULL);
	if (tracers[id].console)
		WriteFile(tracers[id].console, line, length, &done, NULL);
	return length;
}

static DWORD put_wide(DWORD id, DWORD flags, const WCHAR *text)
{
	char narrow[LINE];
	narrow[LINE - 1] = 0;
	return WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, LINE - 1, NULL, NULL) ? put(id, flags, narrow) : 0;
}

EXPORT DWORD WINAPI TracePutsExA(DWORD id, DWORD flags, LPCSTR text) { return text ? put(id, flags, text) : 0; }
EXPORT DWORD WINAPI TracePutsExW(DWORD id, DWORD flags, LPCWSTR text) { return text ? put_wide(id, flags, text) : 0; }

EXPORT DWORD WINAPI TraceVprintfExA(DWORD id, DWORD flags, LPCSTR format, va_list list)
{
	char text[LINE];
	return wvsprintfA(text, format, list) < 0 ? 0 : put(id, flags, text);
}

EXPORT DWORD WINAPI TraceVprintfExW(DWORD id, DWORD flags, LPCWSTR format, va_list list)
{
	WCHAR text[LINE];
	return wvsprintfW(text, format, list) < 0 ? 0 : put_wide(id, flags, text);
}

#define PRINTER(name, type, vary, has_flags, flags_argument) \
	EXPORT DWORD WINAPIV name(DWORD id, has_flags type format, ...) \
	{ \
		va_list list; \
		DWORD length; \
		va_start(list, format); \
		length = vary(id, flags_argument, format, list); \
		va_end(list); \
		return length; \
	}
#define FLAGS DWORD flags,
PRINTER(TracePrintfA, LPCSTR, TraceVprintfExA, , 0)
PRINTER(TracePrintfW, LPCWSTR, TraceVprintfExW, , 0)
PRINTER(TracePrintfExA, LPCSTR, TraceVprintfExA, FLAGS, flags)
PRINTER(TracePrintfExW, LPCWSTR, TraceVprintfExW, FLAGS, flags)
