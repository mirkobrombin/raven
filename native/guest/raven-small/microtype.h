/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The compressed form of TrueType fonts in documents (MicroType Express), and what t2embed.dll puts fonts together with. */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

#define FONT_TAG(a, b, c, d) ((DWORD)(a) << 24 | (DWORD)(b) << 16 | (DWORD)(c) << 8 | (DWORD)(d))

enum { FONT_HEADER = 12, FONT_ENTRY = 16, MOST_FONT_TABLES = 64 };

/* Bytes that grow as they are written. What does not fit in memory is left out, and that is remembered. */
typedef struct {
	BYTE *bytes;
	DWORD size, room;
	BOOL failed;
} byte_buffer;

typedef struct {
	DWORD tag;
	const BYTE *bytes;
	DWORD size;
} font_table;

static inline DWORD get16(const BYTE *at) { return (DWORD)at[0] << 8 | at[1]; }
static inline DWORD get32(const BYTE *at) { return get16(at) << 16 | get16(at + 2); }

static inline void put16(BYTE *at, DWORD value)
{
	at[0] = (BYTE)(value >> 8);
	at[1] = (BYTE)value;
}

static inline void put32(BYTE *at, DWORD value)
{
	put16(at, value >> 16);
	put16(at + 2, value);
}

/* Room for that many more bytes, cleared; NULL when there is none. */
BYTE *buffer_room(byte_buffer *self, DWORD size);
void buffer_add(byte_buffer *self, const void *bytes, DWORD size);
void buffer_byte(byte_buffer *self, DWORD value);
void buffer_word(byte_buffer *self, DWORD value);
void buffer_free(byte_buffer *self);

/* The tables of a font, in the order of its directory. Returns their number, 0 for what is no font. */
DWORD read_tables(const BYTE *bytes, DWORD size, font_table *tables);
font_table *table_of(font_table *tables, DWORD count, DWORD tag);
/* A font of these tables, with its sums. The version is the first four bytes of the font. */
BOOL write_tables(DWORD version, const font_table *tables, DWORD count, byte_buffer *out);

/* Both return FALSE for data that does not hold what it should, or without memory. */
BOOL microtype_unpack(const BYTE *bytes, DWORD size, byte_buffer *font);
BOOL microtype_pack(const BYTE *bytes, DWORD size, byte_buffer *packed);
