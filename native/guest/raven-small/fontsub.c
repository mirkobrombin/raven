/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* fontsub.dll: TrueType fonts with the outlines of some of their characters only, which programs put into documents. Every glyph keeps its
 * number, so the tables that name glyphs stay as they are; the ones left out are empty. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fontsub.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
#define ERR_FORMAT 1006
#define TAG(a, b, c, d) ((DWORD)(a) << 24 | (DWORD)(b) << 16 | (DWORD)(c) << 8 | (DWORD)(d))

enum { HEADER = 12, ENTRY = 16, MOST_TABLES = 64, HEAD_ADJUSTMENT = 8, HEAD_LOCATIONS = 50 };

typedef struct {
	const BYTE *bytes;
	DWORD size;
} table;

typedef struct {
	const BYTE *bytes;
	DWORD size, directory, tables;
	table head, maxp, loca, glyf, cmap;
	DWORD glyphs;
	BOOL long_locations;
	/* One for each glyph that stays. */
	BYTE *kept;
} font;

static DWORD get16(const BYTE *at) { return (DWORD)at[0] << 8 | at[1]; }
static DWORD get32(const BYTE *at) { return get16(at) << 16 | get16(at + 2); }

static void put16(BYTE *at, DWORD value)
{
	at[0] = (BYTE)(value >> 8);
	at[1] = (BYTE)value;
}

static void put32(BYTE *at, DWORD value)
{
	put16(at, value >> 16);
	put16(at + 2, value);
}

static DWORD padded(DWORD size) { return (size + 3) & ~3u; }

/* ---- reading ---- */

static table find_table(const font *self, DWORD tag)
{
	table found = {NULL, 0};
	DWORD index;
	for (index = 0; index < self->tables; ++index) {
		const BYTE *const entry = self->bytes + self->directory + HEADER + index * ENTRY;
		const DWORD offset = get32(entry + 8), size = get32(entry + 12);
		if (get32(entry) != tag || offset > self->size || size > self->size - offset)
			continue;
		found.bytes = self->bytes + offset;
		found.size = size;
		break;
	}
	return found;
}

static BOOL open_font(font *self, const BYTE *bytes, DWORD size, DWORD face)
{
	memset(self, 0, sizeof *self);
	self->bytes = bytes;
	self->size = size;
	if (size >= HEADER && get32(bytes) == TAG('t', 't', 'c', 'f')) {
		if (face >= get32(bytes + 8) || face >= (size - HEADER) / 4)
			return FALSE;
		self->directory = get32(bytes + HEADER + face * 4);
	}
	if (size < HEADER || self->directory > size - HEADER)
		return FALSE;
	self->tables = get16(bytes + self->directory + 4);
	if (!self->tables || self->tables > MOST_TABLES || self->tables * ENTRY > size - self->directory - HEADER)
		return FALSE;
	self->head = find_table(self, TAG('h', 'e', 'a', 'd'));
	self->maxp = find_table(self, TAG('m', 'a', 'x', 'p'));
	self->loca = find_table(self, TAG('l', 'o', 'c', 'a'));
	self->glyf = find_table(self, TAG('g', 'l', 'y', 'f'));
	self->cmap = find_table(self, TAG('c', 'm', 'a', 'p'));
	if (self->head.size < 54 || self->maxp.size < 6 || !self->loca.bytes || !self->glyf.bytes)
		return FALSE;
	self->glyphs = get16(self->maxp.bytes + 4);
	self->long_locations = get16(self->head.bytes + HEAD_LOCATIONS) != 0;
	return self->glyphs && self->loca.size / (self->long_locations ? 4 : 2) > self->glyphs;
}
