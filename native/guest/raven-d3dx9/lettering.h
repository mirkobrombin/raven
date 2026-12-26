/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The letters of the fonts of Direct3D 9 and 10: sheets of glyphs that the system drew once, and the places of a text's letters. */
#pragma once

#include "d3dx.h"

/* What a library does with a sheet, a square texture of white pixels whose alpha is the shade. A new one is empty. */
typedef struct {
	HRESULT (*add)(void *owner, UINT size, UINT levels, void **sheet);
	HRESULT (*fill)(void *owner, void *sheet, UINT level, const RECT *box, const DWORD *pixels);
	void (*release)(void *sheet);
} sheet_methods;

enum { LETTER_BUCKETS = 256 };

typedef struct glyph glyph;
typedef struct character character;

typedef struct {
	const sheet_methods *methods;
	void *owner;
	D3DXFONT_DESCW desc;
	TEXTMETRICW metrics;
	/* The program gets the first context, and may change it: glyphs are drawn with the other one. */
	HDC context, canvas;
	HFONT font;
	HBITMAP bitmap;
	HGDIOBJ first_font, first_bitmap;
	DWORD *pixels;
	LONG canvas_width;
	void *cache;
	UINT glyph_count, cell, sheet_size, levels;
	void **sheets;
	UINT sheet_count, used_cells;
	glyph *glyphs[LETTER_BUCKETS];
	character *characters[LETTER_BUCKETS];
} lettering;

HRESULT lettering_open(lettering *self, const D3DXFONT_DESCW *desc, const sheet_methods *methods, void *owner);
void lettering_close(lettering *self);
/* The sheets are gone with the device they were made on: they are drawn again when they are needed. */
void lettering_forget(lettering *self);
void lettering_describe(const lettering *self, D3DXFONT_DESCA *out);
void lettering_widen(const D3DXFONT_DESCA *desc, D3DXFONT_DESCW *out);

/* S_FALSE and the first glyph for one that the font does not have. The sheet of a blank glyph is null, and nobody holds it for the caller. */
HRESULT lettering_glyph(lettering *self, UINT index, void **sheet, RECT *box, POINT *place);
HRESULT lettering_ready_glyphs(lettering *self, UINT first, UINT last);
HRESULT lettering_ready_characters(lettering *self, UINT first, UINT last);
HRESULT lettering_ready_text(lettering *self, const void *text, BOOL wide, INT count);

/* One letter: its part of the sheet, where that goes, and where the whole glyph would go if the rectangle did not cut it. */
typedef void (*letter_drawer)(void *context, void *sheet, const RECT *from, const RECT *to, const RECT *whole);
BOOL lettering_takes(UINT format);
INT lettering_draw(lettering *self, const void *text, BOOL wide, INT count, RECT *rect, UINT format, letter_drawer draw, void *context);
