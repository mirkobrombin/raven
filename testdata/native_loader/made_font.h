/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A font made here, small and whole, so that every system reads the same one: the letters A to E are boxes of rising widths, and D is made
 * of B. What its owner allows is asked for, and whether it has programs that fit it to the pixels and the tables that go with them. */
#ifndef MADE_FONT_H
#define MADE_FONT_H

#include <windows.h>

enum { MADE_GLYPHS = 7, MADE_TABLES = 10, MADE_HINT_TABLES = 5, MADE_ROOM = 4096 };

typedef struct {
	BYTE bytes[MADE_ROOM];
	DWORD size, tables, begun;
	BOOL hinted;
} made_font;

static void font16(made_font *font, DWORD value)
{
	font->bytes[font->size++] = (BYTE)(value >> 8);
	font->bytes[font->size++] = (BYTE)value;
}

static void font32(made_font *font, DWORD value)
{
	font16(font, value >> 16);
	font16(font, value);
}

static void font_words(made_font *font, const short *words, DWORD count)
{
	for (DWORD at = 0; at < count; ++at)
		font16(font, (WORD)words[at]);
}

static DWORD font_read(const BYTE *at) { return (DWORD)at[0] << 24 | at[1] << 16 | at[2] << 8 | at[3]; }

static void font_place(BYTE *at, DWORD value)
{
	at[0] = (BYTE)(value >> 24);
	at[1] = (BYTE)(value >> 16);
	at[2] = (BYTE)(value >> 8);
	at[3] = (BYTE)value;
}

static DWORD font_sum(const BYTE *bytes, DWORD size)
{
	DWORD sum = 0;
	for (DWORD at = 0; at < size; at += 4)
		sum += font_read(bytes + at);
	return sum;
}

static void font_begin(made_font *font) { font->begun = font->size; }

static void font_end(made_font *font, const char *tag)
{
	BYTE *const entry = font->bytes + 12 + font->tables++ * 16;
	const DWORD size = font->size - font->begun;
	while (font->size & 3)
		font->bytes[font->size++] = 0;
	for (int at = 0; at < 4; ++at)
		entry[at] = (BYTE)tag[at];
	font_place(entry + 4, font_sum(font->bytes + font->begun, font->size - font->begun));
	font_place(entry + 8, font->begun);
	font_place(entry + 12, size);
}

/* A box from the line to the height of the capitals. */
static void font_box(made_font *font, int width, int glyph)
{
	/* What they put on the stack: bytes, words with signs, values that come back, and nothing. */
	static const BYTE bytes[] = {0xb2, 1, 2, 3, 0x21, 0x21, 0x21}, words[] = {0x41, 4, 0xff, 0xff, 1, 0x2c, 0, 5, 0xfe, 0xd4, 0x21, 0x21, 0x21, 0x21},
		mixed[] = {0xb0, 7, 0xb8, 3, 0xe8, 0x40, 16, 9, 1, 9, 2, 9, 3, 9, 4, 9, 5, 9, 6, 250, 251, 252, 255, 0x21, 0x21, 0xb1, 1, 2, 0x20, 0x21}, plain[] = {0x00, 0x01};
	static const struct {
		const BYTE *at;
		int size;
	} programs[MADE_GLYPHS] = {{NULL, 0}, {NULL, 0}, {bytes, sizeof bytes}, {words, sizeof words}, {mixed, sizeof mixed}, {NULL, 0}, {plain, sizeof plain}};
	const int length = font->hinted ? programs[glyph].size : 0;
	const short outline[] = {1, 50, 0, (short)width, 700, 3, (short)length};
	font_words(font, outline, ARRAYSIZE(outline));
	for (int at = 0; at < length; ++at)
		font->bytes[font->size++] = programs[glyph].at[at];
	for (int point = 0; point < 4; ++point)
		font->bytes[font->size++] = 1;
	const short across[] = {50, 0, (short)(width - 50), 0}, up[] = {0, 700, 0, -700};
	font_words(font, across, 4);
	font_words(font, up, 4);
	if (!(length & 1))
		font16(font, 0);
	else
		font->bytes[font->size++] = 0;
}

static void font_name(made_font *font, const WCHAR *const *names, DWORD count)
{
	DWORD offset = 0;
	font16(font, 0);
	font16(font, count);
	font16(font, 6 + count * 12);
	for (DWORD at = 0; at < count; ++at) {
		const DWORD length = lstrlenW(names[at]) * 2;
		const short record[] = {3, 1, 0x409, (short)(at + 1), (short)length, (short)offset};
		font_words(font, record, 6);
		offset += length;
	}
	for (DWORD at = 0; at < count; ++at)
		for (const WCHAR *letter = names[at]; *letter; ++letter)
			font16(font, *letter);
}

static void font_hint_table(made_font *font, const char *tag)
{
	static const struct {
		const char *tag;
		short words[24];
		int count;
	} tables[] = {{"VDMX", {1, 1, 1, 0x0101, 0x0101, 12, 3, 0x0a0c, 10, 9, -2, 11, 9, -3, 12, 11, -3}, 17}, {"cvt ", {0, 100, 500, -300, 3000, -32000, 32000, 5, 243, 5, -1900}, 11},
		{"fpgm", {(short)0xb000, 0x2c2d}, 2}, {"hdmx", {0, 2, 0, 12, 0x0a08, 0x0503, 0x0405, 0x0604, 0x0800, 0, 0x0c0b, 0x0604, 0x0407, 0x0705, 0x0b00, 0}, 16},
		{"prep", {(short)0xb8ff, (short)0xff85, 0x2100}, 3}};
	for (int at = 0; font->hinted && at < ARRAYSIZE(tables); ++at)
		if (tables[at].tag[0] == tag[0] && tables[at].tag[1] == tag[1]) {
			font_begin(font);
			font_words(font, tables[at].words, tables[at].count);
			font_end(font, tag);
		}
}

static void make_font_with(made_font *font, const WCHAR *family, WORD rights, BOOL hinted)
{
	const WCHAR *const names[] = {family, L"Regular", family, family, L"Version 1.00", L"RavenMade"};
	static const short advances[MADE_GLYPHS] = {500, 300, 400, 500, 600, 400, 800};
	DWORD offsets[MADE_GLYPHS + 1], head;
	ZeroMemory(font, sizeof *font);
	font->hinted = hinted;
	const short count = hinted ? MADE_TABLES + MADE_HINT_TABLES : MADE_TABLES;
	font->size = 12 + count * 16;
	font_place(font->bytes, 0x00010000);
	const DWORD size = font->size;
	font->size = 4;
	const short directory[] = {count, 128, 3, (short)(count * 16 - 128)};
	font_words(font, directory, 4);
	font->size = size;

	font_begin(font);
	const short metrics[] = {3, 500, 400, 5, (short)rights, 100, 100, 0, 100, 100, 100, 0, 300, 50, 250, 0, 0x020b, 0x0604, 0x0202, 0x0202, 0x0204, 0, 1, 0, 0, 0, 0, 0, 0,
		0x5256, 0x4e20, 0x40, ' ', 'E', 800, -200, 100, 900, 250, 0, 1, 0, 0, 500, 700, 0, ' ', 1};
	font_words(font, metrics, ARRAYSIZE(metrics));
	font_end(font, "OS/2");
	font_hint_table(font, "VDMX");

	font_begin(font);
	const short characters[] = {0, 1, 3, 1, 0, 12, 4, 40, 0, 6, 4, 1, 2, ' ', 'E', -1, 0, ' ', 'A', -1, 1 - ' ', 2 - 'A', 1, 0, 0, 0};
	font_words(font, characters, ARRAYSIZE(characters));
	font_end(font, "cmap");
	font_hint_table(font, "cvt ");
	font_hint_table(font, "fpgm");

	font_begin(font);
	for (int glyph = 0; glyph < MADE_GLYPHS; ++glyph) {
		offsets[glyph] = font->size - font->begun;
		if (glyph == 5) {
			const short composite[] = {-1, 50, 0, 350, 700, 2, 3, 0};
			font_words(font, composite, ARRAYSIZE(composite));
		} else if (glyph != 1) {
			font_box(font, advances[glyph] - 50, glyph);
		}
	}
	offsets[MADE_GLYPHS] = font->size - font->begun;
	font_end(font, "glyf");
	font_hint_table(font, "hdmx");

	font_begin(font);
	head = font->size;
	font32(font, 0x00010000);
	font32(font, 0x00010000);
	font32(font, 0);
	font32(font, 0x5f0f3cf5);
	const short header[] = {3, 1000, 0, 0, 0, 0, 0, 0, 0, 0, 50, 0, 750, 700, 0, 8, 2, 0, 0};
	font_words(font, header, ARRAYSIZE(header));
	font_end(font, "head");

	font_begin(font);
	const short across[] = {1, 0, 800, -200, 100, 800, 50, 50, 750, 1, 0, 0, 0, 0, 0, 0, 0, MADE_GLYPHS};
	font_words(font, across, ARRAYSIZE(across));
	font_end(font, "hhea");

	font_begin(font);
	for (int glyph = 0; glyph < MADE_GLYPHS; ++glyph) {
		font16(font, advances[glyph]);
		font16(font, 50);
	}
	font_end(font, "hmtx");

	font_begin(font);
	for (int glyph = 0; glyph <= MADE_GLYPHS; ++glyph)
		font16(font, offsets[glyph] / 2);
	font_end(font, "loca");

	font_begin(font);
	const short most[] = {1, 0, MADE_GLYPHS, 4, 1, 4, 1, 1, 0, 0, hinted, 0, hinted ? 64 : 0, hinted ? 32 : 0, 1, 1};
	font_words(font, most, ARRAYSIZE(most));
	font_end(font, "maxp");

	font_begin(font);
	font_name(font, names, ARRAYSIZE(names));
	font_end(font, "name");

	font_begin(font);
	const short postscript[] = {3, 0, 0, 0, -100, 50, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	font_words(font, postscript, ARRAYSIZE(postscript));
	font_end(font, "post");
	font_hint_table(font, "prep");
	font_place(font->bytes + head + 8, 0xb1b0afba - font_sum(font->bytes, font->size));
}

static void make_font(made_font *font, const WCHAR *family, WORD rights) { make_font_with(font, family, rights, FALSE); }

#endif
