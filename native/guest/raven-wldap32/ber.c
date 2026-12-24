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
