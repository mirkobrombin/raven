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
