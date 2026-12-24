/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: memory, and texts between programs and drivers of different widths. */
#include "manager.h"

CRITICAL_SECTION list_lock;

void *take_memory(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1); }

void free_memory(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(instance);
		InitializeCriticalSection(&list_lock);
	} else if (reason == DLL_PROCESS_DETACH && !reserved) {
		DeleteCriticalSection(&list_lock);
	}
	return TRUE;
}

WCHAR *widen(const void *text, SQLINTEGER length, BOOL wide)
{
	WCHAR *out;
	int size;
	if (!text)
		return NULL;
	if (wide) {
		size = length == SQL_NTS ? lstrlenW(text) : length;
		if ((out = take_memory((size + 1) * sizeof(WCHAR))))
			memcpy(out, text, size * sizeof(WCHAR));
		return out;
	}
	if (length == SQL_NTS)
		length = lstrlenA(text);
	size = length ? MultiByteToWideChar(CP_ACP, 0, text, length, NULL, 0) : 0;
	if ((out = take_memory((size + 1) * sizeof(WCHAR))) && size)
		MultiByteToWideChar(CP_ACP, 0, text, length, out, size);
	return out;
}

WCHAR *copy_wide(const WCHAR *text) { return widen(text, SQL_NTS, TRUE); }

static char *narrow(const WCHAR *text, SQLINTEGER length, int *made)
{
	const int count = length == SQL_NTS ? lstrlenW(text) : length;
	const int size = count ? WideCharToMultiByte(CP_ACP, 0, text, count, NULL, 0, NULL, NULL) : 0;
	char *const out = take_memory(size + 1);
	if (out && size)
		WideCharToMultiByte(CP_ACP, 0, text, count, out, size, NULL, NULL);
	*made = size;
	return out;
}

BOOL pass_text(passed *self, const void *text, SQLINTEGER length, BOOL from_wide, BOOL to_wide)
{
	int size;
	self->text = (void *)text;
	self->length = length;
	self->made = NULL;
	if (!text || !from_wide == !to_wide || (length < 0 && length != SQL_NTS))
		return TRUE;
	if (to_wide) {
		self->made = widen(text, length, FALSE);
		size = self->made ? lstrlenW(self->made) : 0;
	} else {
		self->made = narrow(text, length, &size);
	}
	self->text = self->made;
	if (length != SQL_NTS)
		self->length = size;
	return self->made != NULL;
}

void drop_text(passed *self) { free_memory(self->made); }

BOOL await_text(awaited *self, void *out, SQLINTEGER room, BOOL from_wide, BOOL to_wide)
{
	self->at = out;
	self->room = room;
	self->made = NULL;
	if (!out || room <= 0 || !from_wide == !to_wide)
		return TRUE;
	/* A character of UTF-16 may take several bytes in the program's code page and the other way round, so there is room for the longest. */
	if (!from_wide)
		self->room = room * 3;
	self->made = take_memory((self->room + 1) * sizeof(WCHAR));
	self->at = self->made;
	return self->made != NULL;
}

SQLINTEGER put_text(const WCHAR *text, void *out, SQLINTEGER room, BOOL wide, BOOL *whole)
{
	int size;
	*whole = TRUE;
	if (wide) {
		size = lstrlenW(text);
		if (out)
			*whole = size < room;
		if (out && room > 0)
			lstrcpynW(out, text, room);
		return size;
	}
	{
		char *const bytes = narrow(text, SQL_NTS, &size);
		if (out)
			*whole = size < room;
		if (bytes && out && room > 0)
			lstrcpynA(out, bytes, room);
		free_memory(bytes);
	}
	return size;
}

SQLINTEGER give_text(awaited *self, void *out, SQLINTEGER room, SQLINTEGER length, BOOL to_wide, BOOL *whole)
{
	SQLINTEGER size = length;
	*whole = TRUE;
	if (self->made) {
		WCHAR *text = to_wide ? widen(self->made, SQL_NTS, FALSE) : NULL;
		/* What the driver could not write whole keeps the driver's own length, the only one there is. */
		size = put_text(to_wide ? (text ? text : L"") : self->made, out, room, to_wide, whole);
		if (length > size && length >= self->room)
			size = length;
		free_memory(text);
		free_memory(self->made);
	}
	return size;
}
