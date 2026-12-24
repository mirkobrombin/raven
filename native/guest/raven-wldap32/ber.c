/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the basic encoding rules, as far as LDAP uses them. */
#include "directory.h"

/* ---- writing ---- */

void put_raw(writer *to, const void *bytes, DWORD size)
{
	if (to->failed || size > 0x7fffffff - to->size) {
		to->failed = TRUE;
		return;
	}
	if (to->size + size > to->room) {
		const DWORD room = max(to->size + size, to->room * 2 + 256);
		BYTE *const grown = make_room(room);
		if (!grown) {
			to->failed = TRUE;
			return;
		}
		memcpy(grown, to->bytes, to->size);
		give_back(to->bytes);
		to->bytes = grown;
		to->room = room;
	}
	memcpy(to->bytes + to->size, bytes, size);
	to->size += size;
}

void drop_writer(writer *of)
{
	give_back(of->bytes);
	memset(of, 0, sizeof *of);
}

/* The size of what is built has four bytes always, so that nothing moves at its end. */
DWORD begin(writer *to, BYTE tag)
{
	const BYTE head[6] = {tag, 0x84};
	put_raw(to, head, sizeof head);
	return to->size;
}

void end(writer *to, DWORD at)
{
	const DWORD size = to->size - at;
	int index;
	for (index = 0; !to->failed && index < 4; ++index)
		to->bytes[at - 4 + index] = (BYTE)(size >> (24 - index * 8));
}

void put_bytes(writer *to, BYTE tag, const void *bytes, DWORD size)
{
	BYTE head[6] = {tag};
	int count = 0;
	while (size >= 0x80 && count < 4 && size >> count * 8)
		++count;
	if (count) {
		int index;
		head[1] = (BYTE)(0x80 | count);
		for (index = 0; index < count; ++index)
			head[2 + index] = (BYTE)(size >> (count - 1 - index) * 8);
	} else {
		head[1] = (BYTE)size;
	}
	put_raw(to, head, 2 + count);
	put_raw(to, bytes, size);
}

void put_text(writer *to, BYTE tag, const char *text) { put_bytes(to, tag, text, text ? lstrlenA(text) : 0); }

void put_number(writer *to, BYTE tag, LONG value)
{
	const BYTE bytes[4] = {(BYTE)(value >> 24), (BYTE)(value >> 16), (BYTE)(value >> 8), (BYTE)value};
	int from = 0;
	/* As few bytes as keep the sign. */
	while (from < 3 && ((!bytes[from] && !(bytes[from + 1] & 0x80)) || (bytes[from] == 0xff && bytes[from + 1] & 0x80)))
		++from;
	put_bytes(to, tag, bytes + from, 4 - from);
}

void put_flag(writer *to, BYTE tag, BOOL value)
{
	const BYTE byte = value ? 0xff : 0;
	put_bytes(to, tag, &byte, 1);
}

/* ---- reading ---- */

BOOL next_part(part *from, BYTE *tag, part *out)
{
	const BYTE *at = from->at;
	DWORD size;
	int count;
	if (from->end - at < 2)
		return FALSE;
	*tag = *at++;
	size = *at++;
	if (size & 0x80) {
		count = size & 0x7f;
		if (!count || count > 4 || from->end - at < count)
			return FALSE;
		for (size = 0; count; --count)
			size = size << 8 | *at++;
	}
	if ((SIZE_T)(from->end - at) < size)
		return FALSE;
	out->at = at;
	out->end = from->at = at + size;
	return TRUE;
}

BOOL take_part(part *from, BYTE tag, part *out)
{
	part rest = *from;
	BYTE found;
	if (!next_part(&rest, &found, out) || found != tag)
		return FALSE;
	*from = rest;
	return TRUE;
}

LONG number_of(const part *from)
{
	const BYTE *at = from->at;
	ULONG value = at < from->end && *at & 0x80 ? ~0u : 0;
	for (; at < from->end; ++at)
		value = value << 8 | *at;
	return (LONG)value;
}

BOOL take_number(part *from, BYTE tag, LONG *out)
{
	part found;
	if (!take_part(from, tag, &found) || found.at == found.end || found.end - found.at > 4)
		return FALSE;
	*out = number_of(&found);
	return TRUE;
}

char *text_of(const part *from) { return copy_bytes(from->at, from->end - from->at); }

void *shown_text(const part *from, BOOL narrow)
{
	const int size = (int)(from->end - from->at);
	return size ? from_utf8((const char *)from->at, size, narrow) : make_room(sizeof(WCHAR));
}

struct berval *value_of(const part *from)
{
	struct berval *const made = make_room(sizeof *made);
	if (!made)
		return NULL;
	made->bv_len = (ULONG)(from->end - from->at);
	if (!(made->bv_val = copy_bytes(from->at, made->bv_len))) {
		give_back(made);
		return NULL;
	}
	return made;
}
