/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The letters of fonts. A sheet is divided in square cells, one for each glyph, so that the smaller levels of a glyph hold nothing of its
 * neighbours. */
#include "lettering.h"

#include <usp10.h>

enum { TAKEN_FORMATS = DT_CENTER | DT_RIGHT | DT_VCENTER | DT_BOTTOM | DT_WORDBREAK | DT_SINGLELINE | DT_EXPANDTABS | DT_NOCLIP | DT_CALCRECT | DT_RTLREADING,
	LARGEST_USUAL_SHEET = 256, FEW_CHARACTERS = 64, NO_GLYPH = 0xffffffff };

struct glyph {
	glyph *next;
	UINT index, sheet;
	BOOL blank;
	RECT box;
	POINT place;
};

/* A character of the text: the glyph the font has for it, or the one that the system takes from another font. */
struct character {
	character *next;
	UINT value, glyph;
	INT advance;
};

void lettering_forget(lettering *self)
{
	for (UINT bucket = 0; bucket < LETTER_BUCKETS; ++bucket)
		while (self->glyphs[bucket]) {
			glyph *const own = self->glyphs[bucket];
			self->glyphs[bucket] = own->next;
			FREE(own);
		}
	for (UINT index = 0; index < self->sheet_count; ++index)
		self->methods->release(self->sheets[index]);
	FREE(self->sheets);
	self->sheets = NULL;
	self->sheet_count = self->used_cells = 0;
}

void lettering_close(lettering *self)
{
	lettering_forget(self);
	for (UINT bucket = 0; bucket < LETTER_BUCKETS; ++bucket)
		while (self->characters[bucket]) {
			character *const own = self->characters[bucket];
			self->characters[bucket] = own->next;
			FREE(own);
		}
	ScriptFreeCache(&self->cache);
	if (self->canvas) {
		SelectObject(self->canvas, self->first_bitmap);
		SelectObject(self->canvas, self->first_font);
		DeleteDC(self->canvas);
	}
	if (self->context)
		DeleteDC(self->context);
	if (self->bitmap)
		DeleteObject(self->bitmap);
	if (self->font)
		DeleteObject(self->font);
	memset(self, 0, sizeof *self);
}

/* The number of characters the font has glyphs for. */
static UINT count_characters(HDC context)
{
	const DWORD size = GetFontUnicodeRanges(context, NULL);
	GLYPHSET *const set = size ? ALLOC(size) : NULL;
	const UINT count = set && GetFontUnicodeRanges(context, set) ? set->cGlyphsSupported : 0xffff;
	FREE(set);
	return count;
}

/* The number of glyphs, from the font's own table of its greatest values. */
static UINT count_glyphs(HDC context)
{
	BYTE count[2];
	return GetFontData(context, 0x7078616d, 4, count, sizeof count) == sizeof count ? count[0] << 8 | count[1] : 0xffff;
}
