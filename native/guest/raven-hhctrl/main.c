/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: HtmlHelp and its commands, and what the library exports. The windows of help live in a thread of their own, so that a
 * program busy with a dialog of its own still has help, unless the program asks to run them itself. */
#include "hhctrl.h"

HINSTANCE module;
LONG objects;

typedef struct {
	HWND caller;
	const WCHAR *file;
	UINT command;
	DWORD_PTR data;
	BOOL plain;
	HWND result;
} request;

#define RUN_REQUEST (WM_APP + 1)

static DWORD thread;
static HWND desk;
static BOOL own_loop;
static HRESULT last_error;

/* ---- memory and text ---- */

void *allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void *resize(void *memory, SIZE_T size) { return memory ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, memory, size) : allocate(size); }

void release_memory(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

WCHAR *copy_part(const WCHAR *text, int length)
{
	WCHAR *const made = allocate((length + 1) * sizeof *made);
	if (made)
		CopyMemory(made, text, length * sizeof *made);
	return made;
}

WCHAR *copy_text(const WCHAR *text) { return text ? copy_part(text, lstrlenW(text)) : NULL; }

WCHAR *widen(const char *text, int length, UINT code_page)
{
	const int own = !text ? 0 : length < 0 ? lstrlenA(text) : length;
	const int size = own ? MultiByteToWideChar(code_page, 0, text, own, NULL, 0) : 0;
	WCHAR *const made = text ? allocate((size + 1) * sizeof *made) : NULL;
	if (made && size)
		MultiByteToWideChar(code_page, 0, text, own, made, size);
	return made;
}

char *narrow(const WCHAR *text)
{
	const int size = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	char *const made = allocate(size + 1);
	if (made)
		WideCharToMultiByte(CP_ACP, 0, text, -1, made, size, NULL, NULL);
	return made;
}

/* ---- the commands ---- */

/* The text a program gives, in its own kind; a small number is no text. */
static WCHAR *given_text(const request *asked, const void *text)
{
	if ((DWORD_PTR)text < 0x10000)
		return NULL;
	return asked->plain ? widen(text, -1, CP_ACP) : copy_text(text);
}

static WCHAR *join_topics(const listing *from, BOOL titles)
{
	SIZE_T size = 1;
	WCHAR *made, *at;
	int index;
	for (index = 0; index < from->count; ++index)
		size += lstrlenW(titles ? from->entries[index].name : from->entries[index].pages) + 1;
	if (!(at = made = allocate(size * sizeof *made)))
		return NULL;
	for (index = 0; index < from->count; ++index) {
		lstrcpyW(at, titles ? from->entries[index].name : from->entries[index].pages);
		at += lstrlenW(at) + 1;
	}
	return made;
}
