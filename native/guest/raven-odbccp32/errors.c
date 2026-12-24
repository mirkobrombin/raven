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
