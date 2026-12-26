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

static void write_directory(byte_buffer *out, DWORD version, DWORD count)
{
	BYTE *const at = buffer_room(out, FONT_HEADER + count * FONT_ENTRY);
	DWORD power = 1, bits = 0;
	if (!at)
		return;
	while (power * 2 <= count) {
		power *= 2;
		++bits;
	}
	put32(at, version);
	put16(at + 4, count);
	put16(at + 6, power * FONT_ENTRY);
	put16(at + 8, bits);
	put16(at + 10, (count - power) * FONT_ENTRY);
}

static void pad(byte_buffer *out) { buffer_room(out, -out->size & 3); }

BOOL write_tables(DWORD version, const font_table *tables, DWORD count, byte_buffer *out)
{
	DWORD head = 0;
	write_directory(out, version, count);
	for (DWORD at = 0; at < count && !out->failed; ++at) {
		const DWORD place = out->size;
		buffer_add(out, tables[at].bytes, tables[at].size);
		pad(out);
		if (out->failed)
			break;
		if (tables[at].tag == FONT_TAG('h', 'e', 'a', 'd') && tables[at].size >= 12)
			put32(out->bytes + (head = place + 8), 0);
		BYTE *const entry = out->bytes + FONT_HEADER + at * FONT_ENTRY;
		put32(entry, tables[at].tag);
		put32(entry + 4, sum_of(out->bytes + place, out->size - place));
		put32(entry + 8, place);
		put32(entry + 12, tables[at].size);
	}
	if (!out->failed && head)
		put32(out->bytes + head, 0xb1b0afba - sum_of(out->bytes, out->size));
	return !out->failed;
}

/* ---- bits ---- */

/* From the highest bit of each byte to the lowest. Past the end there are zeros, and more of them than a code can take is an error. */
typedef struct {
	const BYTE *bytes;
	DWORD size, at;
	BYTE left;
	BOOL overrun;
} bit_reader;

typedef struct {
	byte_buffer *out;
	BYTE held, count;
} bit_writer;

static DWORD read_bit(bit_reader *self)
{
	if (!self->left) {
		self->left = 8;
		++self->at;
	}
	--self->left;
	if (self->at > self->size) {
		self->overrun = TRUE;
		return 0;
	}
	return (self->bytes[self->at - 1] >> self->left) & 1;
}

static void write_bit(bit_writer *self, DWORD bit)
{
	self->held = (BYTE)((self->held << 1) | bit);
	if (++self->count == 8) {
		buffer_byte(self->out, self->held);
		self->count = self->held = 0;
	}
}

static DWORD read_bits(bit_reader *self, DWORD count)
{
	DWORD value = 0;
	while (count--)
		value = value << 1 | read_bit(self);
	return value;
}

static void write_bits(bit_writer *self, DWORD value, DWORD count)
{
	while (count--)
		write_bit(self, (value >> count) & 1);
}

/* ---- codes that adapt ---- */

enum { PLAIN_CODES = 256, CHUNKS = 8, LONGEST_DISTANCE = 8, REPEATS = 3, MOST_CODES = PLAIN_CODES + CHUNKS * LONGEST_DISTANCE + REPEATS, DISTANT = 512 };
