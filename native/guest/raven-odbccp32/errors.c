/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbccp32 component: memory, texts and the errors of the last call. */
#include "installer.h"

enum { ERRORS = 8 };

static DWORD codes[ERRORS];
static WCHAR *texts[ERRORS];
static int count;

HINSTANCE this_library;

void *take_memory(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1); }

void free_memory(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(instance);
		this_library = instance;
	}
	return TRUE;
}

static WCHAR *widen_bytes(const char *text, int size)
{
	const int wide = MultiByteToWideChar(CP_ACP, 0, text, size, NULL, 0);
	WCHAR *const out = take_memory((wide + 1) * sizeof(WCHAR));
	if (out)
		MultiByteToWideChar(CP_ACP, 0, text, size, out, wide);
	return out;
}

WCHAR *widen(const char *text) { return text ? widen_bytes(text, lstrlenA(text) + 1) : NULL; }

WCHAR *widen_list(const char *list)
{
	const char *at = list;
	if (!list)
		return NULL;
	while (*at)
		at += lstrlenA(at) + 1;
	return widen_bytes(list, (int)(at - list) + 1);
}

BOOL narrow_into(const WCHAR *text, int size, char *out, int room, WORD *length)
{
	const int bytes = size ? WideCharToMultiByte(CP_ACP, 0, text, size, NULL, 0, NULL, NULL) : 0;
	char *const made = take_memory(bytes + 1);
	if (length)
		*length = (WORD)bytes;
	if (!made)
		return FALSE;
	if (size)
		WideCharToMultiByte(CP_ACP, 0, text, size, made, bytes, NULL, NULL);
	if (out && room > 0) {
		const int kept = min(bytes, room - 1);
		memcpy(out, made, kept);
		out[kept] = 0;
	}
	free_memory(made);
	return !out || bytes < room;
}

void clear_errors(void)
{
	while (count)
		free_memory(texts[--count]);
}

static BOOL add_error(DWORD code, const WCHAR *text)
{
	if (count == ERRORS)
		return FALSE;
	codes[count] = code;
	if ((texts[count] = take_memory((lstrlenW(text) + 1) * sizeof(WCHAR))))
		lstrcpyW(texts[count], text);
	++count;
	return TRUE;
}

BOOL refuse(DWORD code)
{
	static const WCHAR *const said[] = {
		L"", L"General installer error", L"Invalid buffer length", L"Invalid window handle", L"Invalid string", L"Invalid type of request",
		L"Component not found in registry", L"Invalid driver or translator name", L"Invalid keyword-value pairs", L"Invalid DSN", L"Invalid INF",
		L"Request failed", L"Invalid install path", L"Could not load the setup or translator library", L"Invalid parameter sequence", L"Invalid log file",
		L"User canceled operation", L"Could not increment or decrement the component usage count", L"Could not create the requested DSN",
		L"Error writing system information", L"Could not remove the DSN", L"Out of memory", L"String right truncated",
	};
	add_error(code, code < ARRAYSIZE(said) ? said[code] : L"");
	return FALSE;
}

SQLRETURN WINAPI SQLInstallerErrorW(WORD index, DWORD *code, LPWSTR out, WORD room, WORD *length)
{
	const WCHAR *text;
	if (!index || index > ERRORS)
		return SQL_ERROR;
	if (index > count)
		return SQL_NO_DATA;
	text = texts[index - 1] ? texts[index - 1] : L"";
	if (code)
		*code = codes[index - 1];
	if (length)
		*length = (WORD)lstrlenW(text);
	if (!out || !room)
		return SQL_SUCCESS_WITH_INFO;
	lstrcpynW(out, text, room);
	return lstrlenW(text) < room ? SQL_SUCCESS : SQL_SUCCESS_WITH_INFO;
}

SQLRETURN WINAPI SQLInstallerError(WORD index, DWORD *code, LPSTR out, WORD room, WORD *length)
{
	WCHAR text[SQL_MAX_MESSAGE_LENGTH];
	const SQLRETURN result = SQLInstallerErrorW(index, code, text, ARRAYSIZE(text), NULL);
	if (!SQL_SUCCEEDED(result))
		return result;
	return narrow_into(text, lstrlenW(text), out, room, length) && out ? SQL_SUCCESS : SQL_SUCCESS_WITH_INFO;
}

/* Setup libraries of drivers say here why they failed. */
SQLRETURN WINAPI SQLPostInstallerErrorW(DWORD code, LPCWSTR text)
{
	if (!code || code > ODBC_ERROR_OUTPUT_STRING_TRUNCATED)
		return SQL_ERROR;
	return add_error(code, text ? text : L"") ? SQL_SUCCESS : SQL_ERROR;
}

SQLRETURN WINAPI SQLPostInstallerError(DWORD code, LPCSTR text)
{
	WCHAR *const wide = widen(text);
	const SQLRETURN result = SQLPostInstallerErrorW(code, wide);
	free_memory(wide);
	return result;
}
