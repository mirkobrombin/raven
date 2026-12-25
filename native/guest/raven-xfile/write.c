/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Writing of DirectX files. */
#include "xfile.h"

#include <stdio.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

typedef struct {
	BYTE *data;
	size_t size, room;
	BOOL text, failed;
	UINT indent;
	size_t list;                /* where the count of the open list of numbers lies */
	BOOL floats;
} writer;

static void put(writer *to, const void *data, size_t size)
{
	if (to->failed)
		return;
	if (to->room - to->size < size) {
		const size_t wanted = MAX(to->room * 2, to->size + size + 4096);
		BYTE *const more = to->data ? HeapReAlloc(GetProcessHeap(), 0, to->data, wanted) : HeapAlloc(GetProcessHeap(), 0, wanted);
		if (!more) {
			to->failed = TRUE;
			return;
		}
		to->data = more;
		to->room = wanted;
	}
	memcpy(to->data + to->size, data, size);
	to->size += size;
}

static void put_text(writer *to, const char *text)
{
	put(to, text, strlen(text));
}

static void put_line(writer *to)
{
	put_text(to, "\r\n");
	for (UINT index = 0; index < to->indent; ++index)
		put_text(to, " ");
}

/* Any token that is no number ends a list. */
static void put_token(writer *to, WORD token)
{
	to->list = 0;
	put(to, &token, 2);
}

static void put_name(writer *to, WORD token, const char *name)
{
	const DWORD length = (DWORD)strlen(name);
	put_token(to, token);
	put(to, &length, 4);
	put(to, name, length);
}

static void put_number(writer *to, BOOL is_float, const void *value)
{
	if (!to->list || to->floats != is_float) {
		const DWORD none = 0;
		put_token(to, is_float ? 7 : 6);
		to->list = to->size;
		to->floats = is_float;
		put(to, &none, 4);
	}
	if (to->failed)
		return;
	DWORD count;
	memcpy(&count, to->data + to->list, 4);
	++count;
	memcpy(to->data + to->list, &count, 4);
	put(to, value, 4);
}

static void put_guid(writer *to, const GUID *id)
{
	char text[48];
	if (!to->text) {
		put_token(to, 5);
		put(to, id, 16);
		return;
	}
	snprintf(text, sizeof text, "<%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x>", (unsigned long)id->Data1, id->Data2, id->Data3, id->Data4[0], id->Data4[1],
		id->Data4[2], id->Data4[3], id->Data4[4], id->Data4[5], id->Data4[6], id->Data4[7]);
	put_text(to, text);
}
