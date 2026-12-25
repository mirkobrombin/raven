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

/* Sixteen bytes a line, in groups, with the address when asked for. */
EXPORT DWORD WINAPI TraceDumpExA(DWORD id, DWORD flags, BYTE *bytes, DWORD count, DWORD group, BOOL addresses, LPCSTR prefix)
{
	DWORD total = 0;
	if (!bytes || (group != 1 && group != 2 && group != 4))
		return 0;
	for (DWORD start = 0; start < count; start += 16) {
		char line[256];
		int length = 0;
		if (prefix)
			lstrcpynA(line, prefix, 64);
		else
			*line = 0;
		length = lstrlenA(line);
		if (addresses)
			length += wsprintfA(line + length, "%p: ", bytes + start);
		for (DWORD index = start; index < min(count, start + 16); index += group)
			for (DWORD each = min(group, count - index); each--;)
				length += wsprintfA(line + length, each ? "%02X" : "%02X ", bytes[index + each]);
		lstrcpyA(line + length, "\r\n");
		total += put(id, flags, line);
	}
	return total;
}

EXPORT DWORD WINAPI TraceDumpExW(DWORD id, DWORD flags, BYTE *bytes, DWORD count, DWORD group, BOOL addresses, LPCWSTR prefix)
{
	char narrow[64] = "";
	if (prefix)
		WideCharToMultiByte(CP_ACP, 0, prefix, -1, narrow, sizeof narrow, NULL, NULL);
	return TraceDumpExA(id, flags, bytes, count, group, addresses, prefix ? narrow : NULL);
}

/* ---- The event log ---- */

EXPORT HANDLE WINAPI RouterLogRegisterW(LPCWSTR source) { return RegisterEventSourceW(NULL, source); }
EXPORT HANDLE WINAPI RouterLogRegisterA(LPCSTR source) { return RegisterEventSourceA(NULL, source); }
EXPORT void WINAPI RouterLogDeregisterW(HANDLE log) { DeregisterEventSource(log); }
EXPORT void WINAPI RouterLogDeregisterA(HANDLE log) { DeregisterEventSource(log); }

/* An error with the event is said in words after the program's own strings. */
#define REPORTER(suffix, character) \
	EXPORT void WINAPI RouterLogEventData##suffix(HANDLE log, DWORD type, DWORD message, DWORD count, DWORD size, character **strings, BYTE *data) \
	{ \
		ReportEvent##suffix(log, (WORD)type, 0, message, NULL, (WORD)count, size, (const character **)strings, data); \
	} \
	EXPORT void WINAPI RouterLogEvent##suffix(HANDLE log, DWORD type, DWORD message, DWORD count, character **strings, DWORD error) \
	{ \
		const character *all[32]; \
		character *said = NULL; \
		if (count >= ARRAYSIZE(all) || (count && !strings)) \
			return; \
		for (DWORD index = 0; index < count; ++index) \
			all[index] = strings[index]; \
		if (error && FormatMessage##suffix(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, \
			(character *)&said, 0, NULL)) \
			all[count++] = said; \
		ReportEvent##suffix(log, (WORD)type, 0, message, NULL, (WORD)count, error ? sizeof error : 0, all, error ? &error : NULL); \
		LocalFree(said); \
	} \
	EXPORT void WINAPI RouterLogEventString##suffix(HANDLE log, DWORD type, DWORD message, DWORD count, character **strings, DWORD error, DWORD index) \
	{ \
		RouterLogEvent##suffix(log, type, message, count, strings, error); \
	} \
	EXPORT void WINAPI LogEvent##suffix(DWORD type, DWORD message, DWORD count, character **strings) \
	{ \
		const HANDLE log = RegisterEventSource##suffix(NULL, SOURCE_##suffix); \
		if (!log) \
			return; \
		RouterLogEvent##suffix(log, type, message, count, strings, 0); \
		DeregisterEventSource(log); \
	} \
	EXPORT void WINAPI LogError##suffix(DWORD message, DWORD count, character **strings, DWORD error) \
	{ \
		const HANDLE log = RegisterEventSource##suffix(NULL, SOURCE_##suffix); \
		if (!log) \
			return; \
		RouterLogEvent##suffix(log, EVENTLOG_ERROR_TYPE, message, count, strings, error); \
		DeregisterEventSource(log); \
	} \
	EXPORT DWORD WINAPI RouterGetErrorString##suffix(DWORD error, character **text) \
	{ \
		if (!text) \
			return ERROR_INVALID_PARAMETER; \
		return FormatMessage##suffix(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, \
			(character *)text, 0, NULL) ? ERROR_SUCCESS : GetLastError(); \
	}
#define SOURCE_A "RemoteAccess"
#define SOURCE_W L"RemoteAccess"
REPORTER(A, char)
REPORTER(W, WCHAR)

/* ---- Work for later ---- */

typedef struct {
	void (WINAPI *function)(void *);
	void *context;
} work;

static DWORD WINAPI run_work(void *context)
{
	const work item = *(work *)context;
	HeapFree(GetProcessHeap(), 0, context);
	item.function(item.context);
	return 0;
}

EXPORT DWORD WINAPI QueueWorkItem(void (WINAPI *function)(void *), void *context, BOOL alertable)
{
	work *const item = HeapAlloc(GetProcessHeap(), 0, sizeof *item);
	if (!item)
		return ERROR_NOT_ENOUGH_MEMORY;
	item->function = function;
	item->context = context;
	if (QueueUserWorkItem(run_work, item, alertable ? WT_EXECUTEINIOTHREAD : WT_EXECUTEDEFAULT))
		return ERROR_SUCCESS;
	HeapFree(GetProcessHeap(), 0, item);
	return GetLastError();
}

EXPORT DWORD WINAPI SetIoCompletionProc(HANDLE file, LPOVERLAPPED_COMPLETION_ROUTINE done)
{
	return BindIoCompletionCallback(file, done, 0) ? ERROR_SUCCESS : GetLastError();
}

EXPORT void WINAPI RouterAssert(PSTR condition, PSTR file, DWORD line, PSTR message)
{
	char text[LINE];
	wsprintfA(text, "%.200s(%lu): %.400s %.400s\r\n", file ? file : "", line, condition ? condition : "", message ? message : "");
	OutputDebugStringA(text);
	DebugBreak();
}

/* No routing protocol is installed. */
EXPORT DWORD WINAPI MprSetupProtocolEnum(DWORD transport, BYTE **buffer, DWORD *count)
{
	if (!buffer || !count)
		return ERROR_INVALID_PARAMETER;
	*buffer = NULL;
	*count = 0;
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI MprSetupProtocolFree(void *buffer) { return buffer ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		InitializeCriticalSection(&guard);
	return TRUE;
}
