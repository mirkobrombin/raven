/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

void *take(SIZE_T size)
{
	return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
}

void give_back(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

WCHAR *copy_part(const WCHAR *text, SIZE_T length)
{
	WCHAR *copy = text ? take((length + 1) * sizeof(WCHAR)) : NULL;
	if (copy)
		memcpy(copy, text, length * sizeof(WCHAR));
	return copy;
}

WCHAR *copy_text(const WCHAR *text)
{
	return text ? copy_part(text, lstrlenW(text)) : NULL;
}

/* The first bytes of a text, or all of it for a length of -1. */
WCHAR *widen_part(const char *text, DWORD length)
{
	WCHAR *wide;
	int size;
	if (!text)
		return NULL;
	if (length == (DWORD)-1)
		length = lstrlenA(text);
	size = length ? MultiByteToWideChar(CP_ACP, 0, text, length, NULL, 0) : 0;
	wide = take((size + 1) * sizeof(WCHAR));
	if (wide && size)
		MultiByteToWideChar(CP_ACP, 0, text, length, wide, size);
	return wide;
}

WCHAR *widen(const char *text)
{
	return widen_part(text, (DWORD)-1);
}

char *narrow(const WCHAR *text)
{
	char *out;
	int size;
	if (!text)
		return NULL;
	size = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	out = take(size + 1);
	if (out)
		WideCharToMultiByte(CP_ACP, 0, text, -1, out, size, NULL, NULL);
	return out;
}

BOOL add_part(struct text *to, const WCHAR *part, SIZE_T length)
{
	if (to->length + length + 1 > to->room) {
		const SIZE_T room = (to->length + length + 64) * 2;
		WCHAR *data = take(room * sizeof(WCHAR));
		if (!data)
			return FALSE;
		if (to->data)
			memcpy(data, to->data, to->length * sizeof(WCHAR));
		give_back(to->data);
		to->data = data;
		to->room = room;
	}
	memcpy(to->data + to->length, part, length * sizeof(WCHAR));
	to->length += length;
	to->data[to->length] = 0;
	return TRUE;
}

BOOL add_text(struct text *to, const WCHAR *part)
{
	return add_part(to, part ? part : L"", part ? lstrlenW(part) : 0);
}
