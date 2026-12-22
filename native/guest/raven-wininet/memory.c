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

BOOL add_number(struct text *to, ULONGLONG value)
{
	WCHAR digits[24];
	int at = ARRAYSIZE(digits);
	do {
		digits[--at] = (WCHAR)(L'0' + value % 10);
		value /= 10;
	} while (value);
	return add_part(to, digits + at, ARRAYSIZE(digits) - at);
}

BOOL add_bytes(struct bytes *to, const void *data, SIZE_T size)
{
	if (to->start + to->length + size > to->room) {
		const SIZE_T room = to->length + size > to->room / 2 ? (to->length + size) * 2 : to->room;
		BYTE *moved = room == to->room ? to->data : take(room);
		if (!moved)
			return FALSE;
		memmove(moved, to->data + to->start, to->length);
		if (moved != to->data)
			give_back(to->data);
		to->data = moved;
		to->room = room;
		to->start = 0;
	}
	memcpy(to->data + to->start + to->length, data, size);
	to->length += size;
	return TRUE;
}

SIZE_T take_bytes(struct bytes *from, void *out, SIZE_T size)
{
	if (size > from->length)
		size = from->length;
	if (size)
		memcpy(out, from->data + from->start, size);
	from->start += size;
	from->length -= size;
	return size;
}

void clear_bytes(struct bytes *bytes)
{
	give_back(bytes->data);
	memset(bytes, 0, sizeof *bytes);
}

/* Compares without case, as schemes, hosts and header names do. */
BOOL starts_with(const WCHAR *text, const WCHAR *start)
{
	const int length = lstrlenW(start);
	return lstrlenW(text) >= length && CompareStringOrdinal(text, length, start, length, TRUE) == CSTR_EQUAL;
}

const WCHAR *find_character(const WCHAR *text, WCHAR character)
{
	while (*text && *text != character)
		++text;
	return *text ? text : NULL;
}

ULONGLONG read_number(const WCHAR *text)
{
	ULONGLONG value = 0;
	while (*text == L' ')
		++text;
	for (; *text >= L'0' && *text <= L'9'; ++text)
		value = value * 10 + (*text - L'0');
	return value;
}

/* The path of a request as it goes to the server: what may not stand there is written as its UTF-8 bytes behind percent signs. */
WCHAR *escape_path(const WCHAR *path)
{
	struct text text = {0};
	if (path[0] != L'/' && !add_text(&text, L"/"))
		return NULL;
	while (*path) {
		static const WCHAR digits[] = L"0123456789ABCDEF";
		const int units = *path >= 0xd800 && *path < 0xdc00 && path[1] ? 2 : 1;
		if (*path > 0x20 && *path < 0x7f) {
			add_part(&text, path, 1);
		} else {
			BYTE bytes[8];
			const int size = WideCharToMultiByte(CP_UTF8, 0, path, units, (char *)bytes, sizeof bytes, NULL, NULL);
			for (int index = 0; index < size; ++index) {
				const WCHAR code[3] = {L'%', digits[bytes[index] >> 4], digits[bytes[index] & 15]};
				add_part(&text, code, 3);
			}
		}
		path += units;
	}
	return text.data;
}

/* Hands a text out with its size: in bytes, or in characters where the function counts those. What fits is answered without the final
 * zero, and what does not with it. */
BOOL give_text(const WCHAR *text, void *buffer, DWORD *size, BOOL wide, BOOL characters)
{
	const DWORD unit = wide && !characters ? sizeof(WCHAR) : 1;
	const DWORD length = wide ? lstrlenW(text) : WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL) - 1;
	if (!size)
		return fail(ERROR_INVALID_PARAMETER);
	if (!buffer || *size < (length + 1) * unit) {
		*size = (length + 1) * unit;
		return fail(ERROR_INSUFFICIENT_BUFFER);
	}
	if (wide)
		memcpy(buffer, text, (length + 1) * sizeof(WCHAR));
	else
		WideCharToMultiByte(CP_ACP, 0, text, -1, buffer, length + 1, NULL, NULL);
	*size = length * unit;
	return TRUE;
}
