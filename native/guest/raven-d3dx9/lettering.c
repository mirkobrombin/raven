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

HRESULT lettering_ready_text(lettering *self, const void *text, BOOL wide, INT count)
{
	wide_run run;
	if (!text && count)
		return D3DERR_INVALIDCALL;
	if (!count)
		return D3D_OK;
	HRESULT result = open_run(text, wide, count, &run) ? D3D_OK : E_OUTOFMEMORY;
	for (INT index = 0; SUCCEEDED(result) && index < run.count; index += units_at(&run, index)) {
		const character *letter;
		const glyph *own;
		result = find_character(self, run.text + index, units_at(&run, index), &letter);
		if (SUCCEEDED(result) && letter->glyph != NO_GLYPH)
			result = find_glyph(self, letter->glyph, &own);
	}
	FREE(run.made);
	return result;
}

HRESULT lettering_ready_characters(lettering *self, UINT first, UINT last)
{
	for (UINT value = first; value <= last && value < 0x10000; ++value) {
		const WCHAR one = (WCHAR)value;
		if (one && FAILED(lettering_ready_text(self, &one, TRUE, 1)))
			break;
	}
	return D3D_OK;
}

/* Where a line may end. Runs of one script stay whole, and marks, numbers and letters are runs of their own. */

enum script { SCRIPT_MARKS, SCRIPT_BLANK, SCRIPT_NUMBERS, SCRIPT_LATIN, SCRIPT_GREEK, SCRIPT_CYRILLIC, SCRIPT_HANGUL, SCRIPT_IDEOGRAPHS, SCRIPT_BLOCKS };

static UINT script_of(WCHAR value)
{
	static const struct { WCHAR first, last; BYTE script; } ranges[] = {{'\t', '\t', SCRIPT_BLANK}, {' ', ' ', SCRIPT_BLANK}, {'0', '9', SCRIPT_NUMBERS},
		{'A', 'Z', SCRIPT_LATIN}, {'a', 'z', SCRIPT_LATIN}, {0xaa, 0xaa, SCRIPT_LATIN}, {0xb5, 0xb7, SCRIPT_LATIN}, {0xba, 0xba, SCRIPT_LATIN}, {0xc0, 0xd6, SCRIPT_LATIN},
		{0xd8, 0xf6, SCRIPT_LATIN}, {0xf8, 0x36f, SCRIPT_LATIN}, {0x370, 0x3ff, SCRIPT_GREEK}, {0x400, 0x52f, SCRIPT_CYRILLIC}, {0x1e00, 0x1eff, SCRIPT_LATIN},
		{0x1f00, 0x1fff, SCRIPT_GREEK}, {0x3040, 0x30ff, SCRIPT_IDEOGRAPHS}, {0x3400, 0x9fff, SCRIPT_IDEOGRAPHS}, {0xac00, 0xd7a3, SCRIPT_HANGUL},
		{0xf900, 0xfaff, SCRIPT_IDEOGRAPHS}, {0xff10, 0xff9f, SCRIPT_IDEOGRAPHS}};
	for (UINT index = 0; index < COUNT(ranges); ++index)
		if (value >= ranges[index].first && value <= ranges[index].last)
			return ranges[index].script;
	return value >= 0x530 && value < 0x1e00 ? SCRIPT_BLOCKS + (value >> 7) : SCRIPT_MARKS;
}

static BOOL may_break(WCHAR before, WCHAR after)
{
	const UINT left = script_of(before), right = script_of(after);
	const BOOL money = before >= 0x20a0 && before <= 0x20cf;
	if (right == SCRIPT_BLANK || IS_LOW_SURROGATE(after))
		return FALSE;
	if (left == SCRIPT_BLANK)
		return TRUE;
	/* A percent sign stays with its number, and a sum with its currency; the marks that end a phrase never start a line. */
	if (after == '%' || after == 0x3001 || after == 0x3002)
		return FALSE;
	if (money || (after >= 0x20a0 && after <= 0x20cf))
		return !money || right == SCRIPT_MARKS;
	return left != right || left == SCRIPT_IDEOGRAPHS;
}

typedef struct {
	INT from, to;
	LONG width;
	BOOL starts_paragraph, after_word;
} text_line;

typedef struct {
	lettering *self;
	wide_run run;
	const character **letters;
	UINT format;
	LONG tab;
	text_line *lines;
	UINT count, room;
	LONG widest;
} layout;

static LONG advance_at(const layout *work, INT index, LONG x)
{
	if (work->run.text[index] == '\t')
		return work->format & DT_EXPANDTABS ? (x / work->tab + 1) * work->tab - x : 0;
	return work->letters[index] ? work->letters[index]->advance : 0;
}

/* The width of a line is without the blanks at its end. */
static LONG width_of(const layout *work, INT from, INT to)
{
	LONG x = 0;
	while (to > from && (script_of(work->run.text[to - 1]) == SCRIPT_BLANK || work->run.text[to - 1] == '\r'))
		--to;
	for (INT index = from; index < to; ++index)
		x += advance_at(work, index, x);
	return x;
}

static BOOL add_line(layout *work, INT from, INT to, BOOL starts_paragraph, BOOL after_word)
{
	if (work->count == work->room) {
		text_line *const more = grow(work->lines, (work->room = work->room ? work->room * 2 : 16) * sizeof *more);
		if (!more)
			return FALSE;
		work->lines = more;
	}
	const LONG width = width_of(work, from, to);
	work->lines[work->count++] = (text_line){from, to, width, starts_paragraph, after_word};
	work->widest = MAX(work->widest, width);
	return TRUE;
}

/* The end of the line that starts here: the last place it may end at before it is too wide, or else the letter that no longer fits. */
static INT line_end(const layout *work, INT from, INT end, LONG room, BOOL *word)
{
	const WCHAR *const text = work->run.text;
	INT last = from;
	LONG x = 0;
	*word = FALSE;
	for (INT index = from; index < end; ++index) {
		const LONG advance = advance_at(work, index, x);
		if (index > from && may_break(text[index - 1], text[index]))
			last = index;
		if (x + advance > room) {
			*word = text[index] == '\t' || last > from;
			return text[index] == '\t' ? index + 1 : last > from ? last : MAX(index, from + units_at(&work->run, from));
		}
		x += advance;
	}
	return end;
}

static BOOL holds_only(const wide_run *run, const char *characters)
{
	INT index = 0;
	while (index < run->count && run->text[index] < 128 && strchr(characters, (char)run->text[index]))
		++index;
	return index == run->count;
}

static BOOL find_lines(layout *work, LONG room)
{
	const BOOL single = (work->format & DT_SINGLELINE) != 0, wraps = work->format & DT_WORDBREAK && !single && room > 0;
	if ((!(work->format & DT_EXPANDTABS) && holds_only(&work->run, "\t")) || (single && holds_only(&work->run, "\r\n")))
		return TRUE;
	for (INT from = 0; from < work->run.count;) {
		INT end = from;
		BOOL starts = TRUE, word = FALSE;
		while (end < work->run.count && (single || work->run.text[end] != '\n'))
			++end;
		do {
			BOOL next_word = FALSE;
			const INT to = wraps ? line_end(work, from, end, room, &next_word) : end;
			if (!add_line(work, from, to, starts, word))
				return FALSE;
			from = to;
			starts = FALSE;
			word = next_word;
		} while (from < end);
		from = end + 1;
	}
	return TRUE;
}

static void draw_letter(const layout *work, const character *what, LONG x, LONG y, const RECT *clip, letter_drawer draw, void *context)
{
	const glyph *own;
	if (!what || what->glyph == NO_GLYPH || FAILED(find_glyph(work->self, what->glyph, &own)) || own->blank)
		return;
	const RECT whole = {x + own->place.x, y + own->place.y, x + own->place.x + own->box.right - own->box.left, y + own->place.y + own->box.bottom - own->box.top};
	RECT to = whole;
	if (!(work->format & DT_NOCLIP) && !IntersectRect(&to, &whole, clip))
		return;
	const RECT from = {own->box.left + to.left - whole.left, own->box.top + to.top - whole.top, own->box.right + to.right - whole.right,
		own->box.bottom + to.bottom - whole.bottom};
	draw(context, work->self->sheets[own->sheet], &from, &to, &whole);
}

static void draw_line(const layout *work, const text_line *line, LONG left, LONG top, const RECT *clip, letter_drawer draw, void *context)
{
	const BOOL reversed = (work->format & DT_RTLREADING) != 0;
	LONG x = 0;
	for (INT from = line->from; from < line->to;) {
		/* The parts between tabs of a line that is read from the right follow each other from there. */
		INT end = from;
		LONG width = 0;
		for (; end < line->to && !(reversed && work->run.text[end] == '\t'); ++end)
			width += advance_at(work, end, x + width);
		const LONG start = left + (reversed ? line->width - x - MIN(width, line->width - x) : x) - x;
		for (; from < end; ++from) {
			draw_letter(work, work->letters[from], start + x, top, clip, draw, context);
			x += advance_at(work, from, x);
		}
		if (end < line->to)
			x += advance_at(work, end, x);
		from = end + 1;
	}
}

BOOL lettering_takes(UINT format)
{
	return !(format & ~TAKEN_FORMATS);
}

static INT place_lines(layout *work, RECT *rect, letter_drawer draw, void *context)
{
	RECT box = rect ? *rect : (RECT){0, 0, 0, 0};
	const LONG spacing = work->self->metrics.tmHeight;
	if (!rect)
		work->format |= DT_NOCLIP;
	if (!find_lines(work, box.right - box.left))
		return 0;
	const UINT format = work->format;
	const LONG height = (LONG)work->count * spacing, widest = work->widest;
	if (!rect)
		SetRect(&box, 0, 0, widest, height);
	/* Text that is read from the right stands there, and the format for the right puts it on the left. */
	const BOOL right = !(format & DT_RTLREADING) != !(format & DT_RIGHT);
	const LONG left = format & DT_CENTER ? (box.left + box.right - widest) / 2 : right ? box.right - widest : box.left;
	const LONG top = format & DT_VCENTER ? (box.top + box.bottom - height) / 2 : format & DT_BOTTOM ? box.bottom - height : box.top;
	if (format & DT_CALCRECT) {
		if (rect)
			SetRect(rect, left, top, left + widest, top + height);
		return top + height - box.top;
	}
	LONG y = top;
	for (UINT index = 0; index < work->count; ++index, y += spacing) {
		const text_line *const line = &work->lines[index];
		/* Below the rectangle no paragraph starts; one that goes on there stops where a word ended a line that was already outside. */
		if (!(format & (DT_NOCLIP | DT_VCENTER | DT_BOTTOM)) && ((line->starts_paragraph && y >= box.bottom) || (line->after_word && y - spacing >= box.bottom)))
			break;
		draw_line(work, line, left + (format & DT_CENTER ? (widest - line->width) / 2 : right ? widest - line->width : 0), y, &box, draw, context);
	}
	return y - box.top;
}

INT lettering_draw(lettering *self, const void *text, BOOL wide, INT count, RECT *rect, UINT format, letter_drawer draw, void *context)
{
	layout work = {.self = self, .format = format, .tab = MAX(self->metrics.tmAveCharWidth * 8, 1)};
	INT height = 0;
	if (!text || !lettering_takes(format))
		return 0;
	work.letters = open_run(text, wide, count, &work.run) ? ALLOC((work.run.count + 1) * sizeof *work.letters) : NULL;
	BOOL whole = work.letters != NULL;
	for (INT index = 0; whole && index < work.run.count; index += units_at(&work.run, index))
		whole = SUCCEEDED(find_character(self, work.run.text + index, units_at(&work.run, index), &work.letters[index]));
	if (whole)
		height = place_lines(&work, rect, draw, context);
	FREE(work.lines);
	FREE(work.letters);
	FREE(work.run.made);
	return height;
}
