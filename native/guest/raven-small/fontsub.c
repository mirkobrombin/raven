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

/* The outline of a glyph; empty for one that has none. */
static table outline(const font *self, DWORD glyph)
{
	table found = {NULL, 0};
	DWORD from, to;
	if (glyph >= self->glyphs)
		return found;
	from = self->long_locations ? get32(self->loca.bytes + glyph * 4) : get16(self->loca.bytes + glyph * 2) * 2;
	to = self->long_locations ? get32(self->loca.bytes + glyph * 4 + 4) : get16(self->loca.bytes + glyph * 2 + 2) * 2;
	if (from >= to || to > self->glyf.size)
		return found;
	found.bytes = self->glyf.bytes + from;
	found.size = to - from;
	return found;
}

/* ---- characters ---- */

/* The part of the character map for a platform and an encoding; the best of Windows' and Unicode's when they do not matter. */
static table character_map(const font *self, DWORD platform, DWORD encoding)
{
	const DWORD count = self->cmap.size >= 4 ? get16(self->cmap.bytes + 2) : 0;
	table found = {NULL, 0};
	DWORD index, best = 0;
	for (index = 0; index < count && 4 + (index + 1) * 8 <= self->cmap.size; ++index) {
		const BYTE *const entry = self->cmap.bytes + 4 + index * 8;
		const DWORD its_platform = get16(entry), its_encoding = get16(entry + 2), offset = get32(entry + 4);
		DWORD worth = its_platform == platform && (its_encoding == encoding || encoding == TTFCFP_DONT_CARE) ? 4 : 0;
		if (!worth)
			worth = its_platform == TTFCFP_MS_PLATFORMID ? its_encoding == TTFCFP_UNICODE_CHAR_SET ? 3 : its_encoding ? 0 : 2 :
				its_platform == TTFCFP_UNICODE_PLATFORMID;
		if (worth <= best || offset > self->cmap.size || self->cmap.size - offset < 8)
			continue;
		best = worth;
		found.bytes = self->cmap.bytes + offset;
		found.size = self->cmap.size - offset;
	}
	return found;
}

static DWORD glyph_in_segments(const table *map, DWORD character)
{
	const DWORD segments = map->size >= 16 ? get16(map->bytes + 6) / 2 : 0;
	const BYTE *const ends = map->bytes + 14, *const starts = ends + segments * 2 + 2, *const deltas = starts + segments * 2, *const offsets = deltas + segments * 2;
	DWORD index;
	if (!segments || 16 + segments * 8 > map->size)
		return 0;
	for (index = 0; index < segments; ++index) {
		const DWORD start = get16(starts + index * 2), offset = get16(offsets + index * 2);
		const BYTE *at;
		DWORD glyph;
		if (character > get16(ends + index * 2))
			continue;
		if (character < start)
			return 0;
		if (!offset)
			return (character + get16(deltas + index * 2)) & 0xffff;
		at = offsets + index * 2 + offset + (character - start) * 2;
		if (at + 2 > map->bytes + map->size)
			return 0;
		glyph = get16(at);
		return glyph ? (glyph + get16(deltas + index * 2)) & 0xffff : 0;
	}
	return 0;
}

static DWORD glyph_in_groups(const table *map, DWORD character)
{
	const DWORD groups = map->size >= 16 ? get32(map->bytes + 12) : 0;
	DWORD index;
	for (index = 0; index < groups && index < (map->size - 16) / 12; ++index) {
		const BYTE *const group = map->bytes + 16 + index * 12;
		if (character >= get32(group) && character <= get32(group + 4))
			return get32(group + 8) + character - get32(group);
	}
	return 0;
}
