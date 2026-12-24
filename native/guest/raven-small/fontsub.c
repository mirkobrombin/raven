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

static DWORD glyph_of(const table *map, DWORD character)
{
	DWORD first;
	if (!map->bytes)
		return 0;
	switch (get16(map->bytes)) {
	case 0:
		return character < 256 && 6 + character < map->size ? map->bytes[6 + character] : 0;
	case 4:
		return glyph_in_segments(map, character);
	case 6:
		first = map->size >= 10 ? get16(map->bytes + 6) : 0;
		if (map->size < 10 || character < first || character - first >= get16(map->bytes + 8) || 12 + (character - first) * 2 > map->size)
			return 0;
		return get16(map->bytes + 10 + (character - first) * 2);
	case 12:
		return glyph_in_groups(map, character);
	default:
		return 0;
	}
}

/* ---- choosing ---- */

/* Keeps the glyphs an outline is made of. Returns whether one was not kept before. */
static BOOL keep_parts(font *self, DWORD glyph)
{
	enum { WORDS = 1, SCALE = 8, MORE = 32, TWO_SCALES = 64, MATRIX = 128 };
	const table drawn = outline(self, glyph);
	DWORD at = 10, flags = MORE;
	BOOL added = FALSE;
	if (drawn.size < 10 || !(drawn.bytes[0] & 0x80))
		return FALSE;
	while (flags & MORE && at + 4 <= drawn.size) {
		const DWORD part = get16(drawn.bytes + at + 2);
		flags = get16(drawn.bytes + at);
		at += (flags & WORDS ? 8 : 6) + (flags & SCALE ? 2 : flags & TWO_SCALES ? 4 : flags & MATRIX ? 8 : 0);
		if (part < self->glyphs && !self->kept[part])
			added = self->kept[part] = 1;
	}
	return added;
}

static void choose(font *self, const table *map, const unsigned short *list, DWORD count, BOOL glyphs)
{
	DWORD index;
	BOOL added = TRUE;
	/* The glyph for characters the font does not have. */
	self->kept[0] = 1;
	for (index = 0; index < count; ++index) {
		const DWORD glyph = glyphs ? list[index] : glyph_of(map, list[index]);
		if (glyph < self->glyphs)
			self->kept[glyph] = 1;
	}
	while (added)
		for (added = FALSE, index = 0; index < self->glyphs; ++index)
			added |= self->kept[index] && keep_parts(self, index);
}

/* ---- writing ---- */

static DWORD kept_size(const font *self)
{
	DWORD index, size = 0;
	for (index = 0; index < self->glyphs; ++index)
		if (self->kept[index])
			size += padded(outline(self, index).size);
	return size;
}

static void write_outlines(const font *self, BYTE *glyf, BYTE *loca, BOOL long_locations)
{
	DWORD index, at = 0;
	for (index = 0; index <= self->glyphs; ++index) {
		table drawn;
		if (long_locations)
			put32(loca + index * 4, at);
		else
			put16(loca + index * 2, at / 2);
		if (index == self->glyphs || !self->kept[index] || !(drawn = outline(self, index)).size)
			continue;
		memcpy(glyf + at, drawn.bytes, drawn.size);
		at += padded(drawn.size);
	}
}

static DWORD sum(const BYTE *bytes, DWORD size)
{
	DWORD total = 0, at;
	for (at = 0; at < size; at += 4)
		total += get32(bytes + at);
	return total;
}

/* The tables that stay; a signature would not hold for the new font. */
static BOOL stays(DWORD tag) { return tag != TAG('D', 'S', 'I', 'G'); }

static DWORD size_of(const font *self, const BYTE *entry, DWORD outlines, BOOL long_locations)
{
	const DWORD tag = get32(entry);
	return tag == TAG('g', 'l', 'y', 'f') ? outlines : tag == TAG('l', 'o', 'c', 'a') ? (self->glyphs + 1) * (long_locations ? 4 : 2) : find_table(self, tag).size;
}

static void write_header(const font *self, BYTE *out, DWORD count)
{
	DWORD power = 1, bits = 0;
	while (power * 2 <= count) {
		power *= 2;
		++bits;
	}
	memcpy(out, self->bytes + self->directory, 4);
	put16(out + 4, count);
	put16(out + 6, power * ENTRY);
	put16(out + 8, bits);
	put16(out + 10, (count - power) * ENTRY);
}

static DWORD write_font(const font *self, BYTE *out, DWORD count, DWORD outlines, BOOL long_locations)
{
	DWORD index, place = HEADER + count * ENTRY, written = 0, loca = 0, glyf = 0, head = 0;
	write_header(self, out, count);
	for (index = 0; index < self->tables; ++index) {
		const BYTE *const entry = self->bytes + self->directory + HEADER + index * ENTRY;
		const DWORD tag = get32(entry), size = size_of(self, entry, outlines, long_locations);
		BYTE *const to = out + HEADER + written * ENTRY;
		if (!stays(tag))
			continue;
		put32(to, tag);
		put32(to + 8, place);
		put32(to + 12, size);
		if (tag == TAG('g', 'l', 'y', 'f'))
			glyf = place;
		else if (tag == TAG('l', 'o', 'c', 'a'))
			loca = place;
		else
			memcpy(out + place, find_table(self, tag).bytes, size);
		if (tag == TAG('h', 'e', 'a', 'd'))
			head = place;
		place += padded(size);
		++written;
	}
	write_outlines(self, out + glyf, out + loca, long_locations);
	put16(out + head + HEAD_LOCATIONS, long_locations);
	put32(out + head + HEAD_ADJUSTMENT, 0);
	for (index = 0; index < count; ++index) {
		BYTE *const entry = out + HEADER + index * ENTRY;
		put32(entry + 4, sum(out + get32(entry + 8), padded(get32(entry + 12))));
	}
	put32(out + head + HEAD_ADJUSTMENT, 0xb1b0afba - sum(out, place));
	return place;
}

static ULONG make_font(font *self, unsigned char **dest, ULONG *dest_size, ULONG *written, CFP_ALLOCPROC allocate)
{
	const DWORD outlines = kept_size(self);
	const BOOL long_locations = outlines > 0x1fffe;
	DWORD index, count = 0, size = HEADER;
	for (index = 0; index < self->tables; ++index) {
		const BYTE *const entry = self->bytes + self->directory + HEADER + index * ENTRY;
		if (!stays(get32(entry)))
			continue;
		if (!find_table(self, get32(entry)).bytes)
			return ERR_FORMAT;
		size += ENTRY + padded(size_of(self, entry, outlines, long_locations));
		++count;
	}
	if (!(*dest = allocate(size)))
		return ERR_MEM;
	memset(*dest, 0, size);
	*written = write_font(self, *dest, count, outlines, long_locations);
	*dest_size = size;
	return 0;
}

EXPORT ULONG __cdecl CreateFontPackage(const unsigned char *source, const ULONG source_size, unsigned char **dest, ULONG *dest_size, ULONG *written,
	const unsigned short flags, const unsigned short face, const unsigned short format, const unsigned short language, const unsigned short platform,
	const unsigned short encoding, const unsigned short *list, const unsigned short count, CFP_ALLOCPROC allocate, CFP_REALLOCPROC reallocate,
	CFP_FREEPROC release, void *reserved)
{
	font self;
	table map;
	ULONG result;
	/* The outlines a document lacks yet, without the font around them, are only for printers that put them together again. */
	if (!source || !dest || !dest_size || !written || !allocate || format > TTFCFP_SUBSET1 || (flags & TTFCFP_FLAGS_SUBSET && !list && count))
		return ERR_GENERIC;
	if (!open_font(&self, source, source_size, flags & TTFCFP_FLAGS_TTC ? face : 0))
		return ERR_FORMAT;
	if (!(self.kept = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, self.glyphs)))
		return ERR_MEM;
	map = character_map(&self, platform, encoding);
	if (!(flags & TTFCFP_FLAGS_SUBSET))
		memset(self.kept, 1, self.glyphs);
	else
		choose(&self, &map, list, count, flags & TTFCFP_FLAGS_GLYPHLIST);
	result = make_font(&self, dest, dest_size, written, allocate);
	HeapFree(GetProcessHeap(), 0, self.kept);
	return result;
}

/* The packages made here are whole fonts: the first one of a document becomes the font to work with, and nothing can be added to it. */
EXPORT ULONG __cdecl MergeFontPackage(const unsigned char *merged, const ULONG merged_size, const unsigned char *package, const ULONG package_size,
	unsigned char **dest, ULONG *dest_size, ULONG *written, const unsigned short mode, CFP_ALLOCPROC allocate, CFP_REALLOCPROC reallocate,
	CFP_FREEPROC release, void *reserved)
{
	font self;
	if (!package || !dest || !dest_size || !written || !allocate || mode > TTFCFP_SUBSET1)
		return ERR_GENERIC;
	if (!open_font(&self, package, package_size, 0))
		return ERR_FORMAT;
	if (!(*dest = allocate(package_size)))
		return ERR_MEM;
	memcpy(*dest, package, package_size);
	*dest_size = *written = package_size;
	return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
