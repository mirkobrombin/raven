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

HRESULT lettering_open(lettering *self, const D3DXFONT_DESCW *desc, const sheet_methods *methods, void *owner)
{
	memset(self, 0, sizeof *self);
	self->methods = methods;
	self->owner = owner;
	self->desc = *desc;
	self->desc.FaceName[LF_FACESIZE - 1] = 0;
	self->context = CreateCompatibleDC(NULL);
	self->canvas = CreateCompatibleDC(NULL);
	self->font = CreateFontW(desc->Height, desc->Width, 0, 0, desc->Weight, desc->Italic, FALSE, FALSE, desc->CharSet, desc->OutputPrecision, CLIP_DEFAULT_PRECIS,
		desc->Quality, desc->PitchAndFamily, self->desc.FaceName);
	if (!self->context || !self->canvas || !self->font) {
		lettering_close(self);
		return D3DXERR_INVALIDDATA;
	}
	SelectObject(self->context, self->font);
	GetTextMetricsW(self->context, &self->metrics);
	self->canvas_width = MAX(self->metrics.tmMaxCharWidth, self->metrics.tmHeight);
	const BITMAPINFO info = {.bmiHeader = {sizeof info.bmiHeader, self->canvas_width, -self->metrics.tmHeight, 1, 32, BI_RGB}};
	self->bitmap = CreateDIBSection(self->canvas, &info, DIB_RGB_COLORS, (void **)&self->pixels, NULL, 0);
	if (!self->bitmap) {
		lettering_close(self);
		return E_OUTOFMEMORY;
	}
	self->first_font = SelectObject(self->canvas, self->font);
	self->first_bitmap = SelectObject(self->canvas, self->bitmap);
	SetTextColor(self->canvas, 0xffffff);
	SetBkMode(self->canvas, TRANSPARENT);
	self->glyph_count = count_glyphs(self->context);
	UINT levels = 1;
	for (self->cell = 1; self->cell < (UINT)self->metrics.tmHeight; self->cell *= 2)
		++levels;
	self->levels = desc->MipLevels && desc->MipLevels < levels ? desc->MipLevels : levels;
	self->sheet_size = MAX(MIN(self->cell * (count_characters(self->context) <= FEW_CHARACTERS ? 8 : 16), LARGEST_USUAL_SHEET), self->cell);
	return D3D_OK;
}

void lettering_describe(const lettering *self, D3DXFONT_DESCA *out)
{
	memcpy(out, &self->desc, FIELD_OFFSET(D3DXFONT_DESCA, FaceName));
	WideCharToMultiByte(CP_ACP, 0, self->desc.FaceName, -1, out->FaceName, LF_FACESIZE, NULL, NULL);
}

void lettering_widen(const D3DXFONT_DESCA *desc, D3DXFONT_DESCW *out)
{
	memcpy(out, desc, FIELD_OFFSET(D3DXFONT_DESCA, FaceName));
	if (!MultiByteToWideChar(CP_ACP, 0, desc->FaceName, -1, out->FaceName, LF_FACESIZE))
		out->FaceName[0] = 0;
}

/* Draws a glyph alone, and finds the box of its ink. */
static BOOL draw_alone(lettering *self, UINT index, RECT *ink)
{
	const LONG height = self->metrics.tmHeight, width = self->canvas_width;
	const WORD one = (WORD)index;
	const int advance = (int)width;
	const GOFFSET none = {0, 0};
	const SCRIPT_ANALYSIS analysis = {0};
	GdiFlush();
	memset(self->pixels, 0, (size_t)width * height * sizeof *self->pixels);
	ScriptTextOut(self->canvas, &self->cache, 0, 0, 0, NULL, &analysis, NULL, 0, &one, 1, &advance, NULL, &none);
	GdiFlush();
	SetRect(ink, width, height, 0, 0);
	for (LONG y = 0; y < height; ++y)
		for (LONG x = 0; x < width; ++x)
			if (self->pixels[y * width + x] & 0xff00) {
				ink->left = MIN(ink->left, x);
				ink->right = MAX(ink->right, x + 1);
				ink->top = MIN(ink->top, y);
				ink->bottom = MAX(ink->bottom, y + 1);
			}
	return ink->left < ink->right;
}

/* Cells are taken in the order of interleaved bits: each square of four, sixteen and so on is full before the next one starts. */
static UINT even_bits(UINT value)
{
	UINT out = 0;
	for (UINT bit = 0; bit < 16; ++bit)
		out |= (value >> 2 * bit & 1) << bit;
	return out;
}

static HRESULT next_cell(lettering *self, UINT *sheet, POINT *corner)
{
	const UINT across = self->sheet_size / self->cell;
	if (!self->sheet_count || self->used_cells == across * across) {
		void **const sheets = grow(self->sheets, (self->sheet_count + 1) * sizeof *sheets);
		if (!sheets)
			return E_OUTOFMEMORY;
		self->sheets = sheets;
		const HRESULT result = self->methods->add(self->owner, self->sheet_size, self->levels, &sheets[self->sheet_count]);
		if (FAILED(result))
			return result;
		++self->sheet_count;
		self->used_cells = 0;
	}
	*sheet = self->sheet_count - 1;
	corner->x = (LONG)(even_bits(self->used_cells) * self->cell);
	corner->y = (LONG)(even_bits(self->used_cells >> 1) * self->cell);
	++self->used_cells;
	return D3D_OK;
}

static HRESULT draw_glyph(lettering *self, glyph *own)
{
	const LONG cell = (LONG)self->cell, height = self->metrics.tmHeight;
	RECT ink;
	POINT corner;
	own->blank = !draw_alone(self, own->index, &ink);
	if (own->blank)
		return D3D_OK;
	HRESULT result = next_cell(self, &own->sheet, &corner);
	DWORD *const pixels = SUCCEEDED(result) ? ALLOC((size_t)cell * cell * sizeof *pixels) : NULL;
	if (!pixels)
		return SUCCEEDED(result) ? E_OUTOFMEMORY : result;
	/* The ink lies in the middle of its cell, and an empty pixel on each side goes with it, for a filter to fade into. */
	const LONG x = (cell - ink.right) >> 1, y = (cell - height) >> 1;
	for (LONG row = 0; row < cell; ++row)
		for (LONG column = 0; column < cell; ++column) {
			const BOOL inside = row - y >= ink.top && row - y < ink.bottom && column - x >= ink.left && column - x < ink.right;
			const DWORD shade = inside ? self->pixels[(row - y) * self->canvas_width + column - x] >> 8 & 0xff : 0;
			pixels[row * cell + column] = shade << 24 | 0xffffff;
		}
	own->place.x = MAX(x + ink.left - 1, 0) - x;
	own->place.y = MAX(y + ink.top - 1, 0) - y;
	SetRect(&own->box, corner.x + x + own->place.x, corner.y + y + own->place.y, corner.x + MIN(x + ink.right + 1, cell), corner.y + MIN(y + ink.bottom + 1, cell));
	for (UINT level = 0; level < self->levels && SUCCEEDED(result); ++level) {
		const LONG size = cell >> level;
		const RECT box = {corner.x >> level, corner.y >> level, (corner.x >> level) + size, (corner.y >> level) + size};
		result = self->methods->fill(self->owner, self->sheets[own->sheet], level, &box, pixels);
		/* Each pixel of the next level is the mean of four. */
		for (LONG row = 0; row < size / 2; ++row)
			for (LONG column = 0; column < size / 2; ++column) {
				const DWORD *const from = &pixels[(row * size + column) * 2];
				const DWORD sum = (from[0] >> 24) + (from[1] >> 24) + (from[size] >> 24) + (from[size + 1] >> 24);
				pixels[row * (size / 2) + column] = (sum + 2) / 4 << 24 | 0xffffff;
			}
	}
	FREE(pixels);
	return result;
}

static HRESULT find_glyph(lettering *self, UINT index, const glyph **out)
{
	glyph **const bucket = &self->glyphs[index % LETTER_BUCKETS];
	for (const glyph *own = *bucket; own; own = own->next)
		if (own->index == index) {
			*out = own;
			return D3D_OK;
		}
	glyph *const own = ALLOC(sizeof *own);
	if (!own)
		return E_OUTOFMEMORY;
	own->index = index;
	const HRESULT result = draw_glyph(self, own);
	if (FAILED(result)) {
		FREE(own);
		return result;
	}
	own->next = *bucket;
	*bucket = own;
	*out = own;
	return D3D_OK;
}

HRESULT lettering_glyph(lettering *self, UINT index, void **sheet, RECT *box, POINT *place)
{
	const glyph *own;
	index &= 0xffff;
	const BOOL known = index < self->glyph_count;
	const HRESULT result = find_glyph(self, known ? index : 0, &own);
	if (FAILED(result))
		return result;
	*sheet = own->blank ? NULL : self->sheets[own->sheet];
	if (box)
		*box = own->box;
	if (place)
		*place = own->place;
	return known ? S_OK : S_FALSE;
}

HRESULT lettering_ready_glyphs(lettering *self, UINT first, UINT last)
{
	const glyph *own;
	for (UINT index = first; index <= last && index < self->glyph_count; ++index)
		if (FAILED(find_glyph(self, index, &own)))
			break;
	return D3D_OK;
}

/* Characters that only say how others are read, and those that end lines, are never drawn. */
static BOOL is_silent(UINT value)
{
	return value < ' ' || (value >= 0x200b && value <= 0x200f) || (value >= 0x202a && value <= 0x202e) || (value >= 0x2060 && value <= 0x2069) || value == 0xfeff;
}

static HRESULT find_character(lettering *self, const WCHAR *text, INT units, const character **out)
{
	const UINT value = units == 2 ? 0x10000 + ((text[0] - 0xd800) << 10) + (text[1] - 0xdc00) : text[0];
	character **const bucket = &self->characters[value % LETTER_BUCKETS];
	for (const character *own = *bucket; own; own = own->next)
		if (own->value == value) {
			*out = own;
			return D3D_OK;
		}
	character *const own = ALLOC(sizeof *own);
	if (!own)
		return E_OUTOFMEMORY;
	own->value = value;
	own->glyph = NO_GLYPH;
	if (!is_silent(value)) {
		SCRIPT_ANALYSIS analysis = {0};
		SCRIPT_VISATTR attributes[4];
		WORD glyphs[4], clusters[2];
		int advances[4], count = 0;
		GOFFSET offsets[4];
		ABC all;
		if (SUCCEEDED(ScriptShape(self->canvas, &self->cache, text, units, COUNT(glyphs), &analysis, glyphs, clusters, attributes, &count)) && count &&
			SUCCEEDED(ScriptPlace(self->canvas, &self->cache, glyphs, count, attributes, &analysis, advances, offsets, &all))) {
			own->glyph = glyphs[0];
			own->advance = advances[0];
		}
	}
	own->next = *bucket;
	*bucket = own;
	*out = own;
	return D3D_OK;
}

/* A text as wide characters: the program's own, or a copy to free. */
typedef struct {
	const WCHAR *text;
	WCHAR *made;
	INT count;
} wide_run;

static BOOL open_run(const void *text, BOOL wide, INT count, wide_run *out)
{
	INT length = 0;
	/* The count may be more than the text has. */
	while (length != count && (wide ? ((const WCHAR *)text)[length] : ((const char *)text)[length]))
		++length;
	*out = (wide_run){text, NULL, length};
	if (wide || !length)
		return TRUE;
	out->count = MultiByteToWideChar(CP_ACP, 0, text, length, NULL, 0);
	out->text = out->made = ALLOC((out->count + 1) * sizeof(WCHAR));
	return out->made && MultiByteToWideChar(CP_ACP, 0, text, length, out->made, out->count) == out->count;
}

static INT units_at(const wide_run *run, INT index)
{
	return index + 1 < run->count && IS_HIGH_SURROGATE(run->text[index]) && IS_LOW_SURROGATE(run->text[index + 1]) ? 2 : 1;
}
