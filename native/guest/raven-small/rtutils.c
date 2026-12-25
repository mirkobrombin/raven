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
