/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* MicroType Express, as its public specification describes it: outlines, control values and device metrics are written in fewer bytes, what
 * the instructions push and the instructions themselves go into blocks of their own, and each of the three blocks is compressed with
 * copies of what came before and codes that adapt to what is met. */
#include "microtype.h"

/* ---- buffers ---- */

BYTE *buffer_room(byte_buffer *self, DWORD size)
{
	if (self->failed || size > 0x7fffffff - self->size) {
		self->failed = TRUE;
		return NULL;
	}
	if (self->size + size > self->room) {
		const DWORD room = max(self->size + size, self->room > 0x3fffffff ? 0x7fffffff : self->room * 2 + 256);
		BYTE *const grown = self->bytes ? HeapReAlloc(GetProcessHeap(), 0, self->bytes, room) : HeapAlloc(GetProcessHeap(), 0, room);
		if (!grown) {
			self->failed = TRUE;
			return NULL;
		}
		self->bytes = grown;
		self->room = room;
	}
	BYTE *const at = self->bytes + self->size;
	memset(at, 0, size);
	self->size += size;
	return at;
}

void buffer_add(byte_buffer *self, const void *bytes, DWORD size)
{
	BYTE *const at = buffer_room(self, size);
	if (at)
		memcpy(at, bytes, size);
}

void buffer_byte(byte_buffer *self, DWORD value)
{
	const BYTE byte = (BYTE)value;
	buffer_add(self, &byte, 1);
}

void buffer_word(byte_buffer *self, DWORD value)
{
	BYTE bytes[2];
	put16(bytes, value);
	buffer_add(self, bytes, sizeof bytes);
}

void buffer_free(byte_buffer *self)
{
	if (self->bytes)
		HeapFree(GetProcessHeap(), 0, self->bytes);
	memset(self, 0, sizeof *self);
}

/* ---- fonts ---- */

DWORD read_tables(const BYTE *bytes, DWORD size, font_table *tables)
{
	const DWORD count = size >= FONT_HEADER ? get16(bytes + 4) : 0;
	if (!count || count > MOST_FONT_TABLES || FONT_HEADER + count * FONT_ENTRY > size)
		return 0;
	for (DWORD at = 0; at < count; ++at) {
		const BYTE *const entry = bytes + FONT_HEADER + at * FONT_ENTRY;
		const DWORD offset = get32(entry + 8), length = get32(entry + 12);
		if (offset > size || length > size - offset)
			return 0;
		tables[at].tag = get32(entry);
		tables[at].bytes = bytes + offset;
		tables[at].size = length;
	}
	return count;
}

font_table *table_of(font_table *tables, DWORD count, DWORD tag)
{
	static font_table none;
	for (DWORD at = 0; at < count; ++at)
		if (tables[at].tag == tag)
			return &tables[at];
	memset(&none, 0, sizeof none);
	return &none;
}

static DWORD sum_of(const BYTE *bytes, DWORD size)
{
	DWORD total = 0;
	for (DWORD at = 0; at < size; at += 4)
		total += get32(bytes + at);
	return total;
}
