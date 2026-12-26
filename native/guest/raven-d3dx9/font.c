/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Fonts of Direct3D 9: a text is a sprite for each of its letters. */
#include "lettering.h"

typedef struct {
	ID3DXFont ID3DXFont_iface;
	LONG references;
	IDirect3DDevice9 *device;
	lettering letters;
	D3DPOOL pool;
	DWORD usage;
	ID3DXSprite *sprite;
} font;

static HRESULT fill_box(void *owner, void *sheet, UINT level, const RECT *box, const DWORD *pixels)
{
	D3DLOCKED_RECT locked;
	(void)owner;
	const HRESULT result = IDirect3DTexture9_LockRect((IDirect3DTexture9 *)sheet, level, &locked, box, 0);
	if (FAILED(result))
		return result;
	const LONG width = box->right - box->left;
	for (LONG row = 0; row < box->bottom - box->top; ++row)
		memcpy((BYTE *)locked.pBits + row * locked.Pitch, pixels + row * width, width * sizeof *pixels);
	return IDirect3DTexture9_UnlockRect((IDirect3DTexture9 *)sheet, level);
}

static HRESULT add_sheet(void *owner, UINT size, UINT levels, void **out)
{
	const font *const self = owner;
	IDirect3DTexture9 *made;
	DWORD *const empty = ALLOC((size_t)size * size * sizeof *empty);
	if (!empty)
		return E_OUTOFMEMORY;
	for (UINT index = 0; index < size * size; ++index)
		empty[index] = 0xffffff;
	HRESULT result = IDirect3DDevice9_CreateTexture(self->device, size, size, levels, self->usage, D3DFMT_A8R8G8B8, self->pool, &made, NULL);
	if (SUCCEEDED(result)) {
		for (UINT level = 0; level < levels && SUCCEEDED(result); ++level) {
			const RECT all = {0, 0, (LONG)(size >> level), (LONG)(size >> level)};
			result = fill_box(owner, made, level, &all, empty);
		}
		if (SUCCEEDED(result))
			*out = made;
		else
			IDirect3DTexture9_Release(made);
	}
	FREE(empty);
	return result;
}

static void release_sheet(void *sheet)
{
	IDirect3DTexture9_Release((IDirect3DTexture9 *)sheet);
}

static const sheet_methods sheets = {add_sheet, fill_box, release_sheet};

static void font_free(font *self)
{
	lettering_close(&self->letters);
	if (self->sprite)
		ID3DXSprite_Release(self->sprite);
	IDirect3DDevice9_Release(self->device);
	FREE(self);
}
COUNTED(font, font, ID3DXFont)
DEVICE_OF(font, font, ID3DXFont)

static HRESULT WINAPI font_get_desc_a(ID3DXFont *iface, D3DXFONT_DESCA *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	lettering_describe(&((font *)iface)->letters, out);
	return D3D_OK;
}

static HRESULT WINAPI font_get_desc_w(ID3DXFont *iface, D3DXFONT_DESCW *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = ((font *)iface)->letters.desc;
	return D3D_OK;
}

static BOOL WINAPI font_metrics_a(ID3DXFont *iface, TEXTMETRICA *out)
{
	return GetTextMetricsA(((font *)iface)->letters.context, out);
}

static BOOL WINAPI font_metrics_w(ID3DXFont *iface, TEXTMETRICW *out)
{
	return GetTextMetricsW(((font *)iface)->letters.context, out);
}

static HDC WINAPI font_get_context(ID3DXFont *iface)
{
	return ((font *)iface)->context;
}

/* A place for a glyph on the last sheet, in rows, or on a new one. */
static HRESULT find_room(font *self, UINT width, UINT height, UINT *left, UINT *top)
{
	sheet *last = self->sheet_count ? &self->sheets[self->sheet_count - 1] : NULL;
	if (last && last->x + width > self->sheet_size) {
		last->x = 0;
		last->y += last->tallest;
		last->tallest = 0;
	}
	if (!last || last->y + height > self->sheet_size) {
		sheet *const sheets = grow(self->sheets, (self->sheet_count + 1) * sizeof *sheets);
		if (!sheets)
			return E_OUTOFMEMORY;
		self->sheets = sheets;
		last = &sheets[self->sheet_count];
		memset(last, 0, sizeof *last);
		const HRESULT result = D3DXCreateTexture(self->device, self->sheet_size, self->sheet_size, self->desc.MipLevels, self->usage, self->format,
			self->pool, &last->texture);
		if (FAILED(result))
			return result;
		++self->sheet_count;
		/* White everywhere: only the alpha tells the glyphs from what is between them. */
		for (UINT level = 0; level < IDirect3DTexture9_GetLevelCount(last->texture); ++level) {
			opened to;
			if (FAILED(open_level((IDirect3DBaseTexture9 *)last->texture, 0, level, TRUE, &to)))
				continue;
			static const DWORD white = 0x00ffffff;
			const picture one = {format_of(D3DFMT_A8R8G8B8), (BYTE *)&white, 4, 0, 0, 0, 0, 1, 1, 1, 1, 1, NULL};
			copy_picture(&to.view, &one, D3DX_FILTER_POINT, 0);
			close_opened(&to);
		}
	}
	*left = last->x;
	*top = last->y;
	last->x += width;
	last->tallest = MAX(last->tallest, height);
	return D3D_OK;
}

static HRESULT draw_glyph(font *self, glyph *own)
{
	static const MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
	GLYPHMETRICS metrics;
	const BOOL plain = self->desc.Quality == NONANTIALIASED_QUALITY;
	const UINT form = (plain ? GGO_BITMAP : GGO_GRAY8_BITMAP) | GGO_GLYPH_INDEX;
	const DWORD size = GetGlyphOutlineW(self->context, own->index, form, &metrics, 0, NULL, &same);
	if (size == GDI_ERROR || !size) {
		/* A blank: nothing to draw. */
		SetRectEmpty(&own->box);
		return D3D_OK;
	}
	BYTE *const bits = ALLOC(size);
	if (!bits)
		return E_OUTOFMEMORY;
	GetGlyphOutlineW(self->context, own->index, form, &metrics, size, bits, &same);
	const UINT width = metrics.gmBlackBoxX, height = metrics.gmBlackBoxY, pitch = plain ? (width + 31) / 32 * 4 : (width + 3) & ~3u;
	UINT left, top;
	/* An empty pixel on each side keeps neighbours out of a filtered glyph. */
	HRESULT result = find_room(self, width + 2, height + 2, &left, &top);
	if (SUCCEEDED(result)) {
		sheet *const last = &self->sheets[self->sheet_count - 1];
		IDirect3DSurface9 *surface;
		opened to;
		const RECT box = {(LONG)left + 1, (LONG)top + 1, (LONG)(left + 1 + width), (LONG)(top + 1 + height)};
		own->sheet = self->sheet_count - 1;
		own->box = box;
		own->place.x = metrics.gmptGlyphOrigin.x;
		own->place.y = self->metrics.tmAscent - metrics.gmptGlyphOrigin.y;
		result = IDirect3DTexture9_GetSurfaceLevel(last->texture, 0, &surface);
		if (SUCCEEDED(result)) {
			result = open_surface(surface, &box, TRUE, &to);
			IDirect3DSurface9_Release(surface);
		}
		if (SUCCEEDED(result)) {
			DWORD *const pixels = ALLOC((size_t)width * height * 4);
			for (UINT y = 0; pixels && y < height; ++y)
				for (UINT x = 0; x < width; ++x) {
					const BYTE *const row = bits + (size_t)y * pitch;
					const UINT shade = plain ? row[x / 8] >> (7 - x % 8) & 1 ? 255 : 0 : MIN(row[x], 64) * 255u / 64;
					pixels[(size_t)y * width + x] = shade << 24 | 0xffffff;
				}
			const picture from = {format_of(D3DFMT_A8R8G8B8), (BYTE *)pixels, width * 4, 0, 0, 0, 0, width, height, 1, width, height, NULL};
			result = pixels ? copy_picture(&to.view, &from, D3DX_FILTER_NONE, 0) : E_OUTOFMEMORY;
			close_opened(&to);
			FREE(pixels);
			last->changed = TRUE;
		}
	}
	FREE(bits);
	return result;
}

static HRESULT find_glyph(font *self, UINT index, glyph **out)
{
	glyph **const bucket = &self->glyphs[index % BUCKETS];
	for (glyph *own = *bucket; own; own = own->next)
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

/* The smaller levels of the sheets that got glyphs since. */
static void refresh_sheets(font *self)
{
	for (UINT index = 0; index < self->sheet_count; ++index)
		if (self->sheets[index].changed) {
			D3DXFilterTexture((IDirect3DBaseTexture9 *)self->sheets[index].texture, NULL, 0, D3DX_DEFAULT);
			self->sheets[index].changed = FALSE;
		}
}

static HRESULT WINAPI font_glyph_data(ID3DXFont *iface, UINT index, IDirect3DTexture9 **texture, RECT *box, POINT *place)
{
	font *const self = (font *)iface;
	glyph *own;
	const HRESULT result = find_glyph(self, index, &own);
	if (FAILED(result))
		return result;
	refresh_sheets(self);
	const BOOL drawn = !IsRectEmpty(&own->box);
	if (texture) {
		*texture = drawn ? self->sheets[own->sheet].texture : NULL;
		if (*texture)
			IDirect3DTexture9_AddRef(*texture);
	}
	if (box)
		*box = own->box;
	if (place)
		*place = own->place;
	return D3D_OK;
}

static HRESULT WINAPI font_preload_glyphs(ID3DXFont *iface, UINT first, UINT last)
{
	glyph *own;
	for (UINT index = first; index <= last && index < 65536; ++index)
		if (FAILED(find_glyph((font *)iface, index, &own)))
			break;
	refresh_sheets((font *)iface);
	return D3D_OK;
}

static HRESULT WINAPI font_preload_text_w(ID3DXFont *iface, const WCHAR *text, INT count)
{
	font *const self = (font *)iface;
	if (!text)
		return D3DERR_INVALIDCALL;
	if (count < 0)
		count = lstrlenW(text);
	WORD *const indices = ALLOC((count + 1) * sizeof *indices);
	if (!indices)
		return E_OUTOFMEMORY;
	GetGlyphIndicesW(self->context, text, count, indices, 0);
	for (INT index = 0; index < count; ++index) {
		glyph *own;
		if (FAILED(find_glyph(self, indices[index], &own)))
			break;
	}
	FREE(indices);
	refresh_sheets(self);
	return D3D_OK;
}

static HRESULT WINAPI font_preload_characters(ID3DXFont *iface, UINT first, UINT last)
{
	for (UINT character = first; character <= last && character < 65536; ++character) {
		const WCHAR one = (WCHAR)character;
		font_preload_text_w(iface, &one, 1);
	}
	return D3D_OK;
}

static WCHAR *counted_wide(const char *text, INT count, INT *length)
{
	if (count < 0)
		count = lstrlenA(text);
	*length = count ? MultiByteToWideChar(CP_ACP, 0, text, count, NULL, 0) : 0;
	WCHAR *const out = ALLOC((*length + 1) * sizeof *out);
	if (out && *length)
		MultiByteToWideChar(CP_ACP, 0, text, count, out, *length);
	return out;
}

static HRESULT WINAPI font_preload_text_a(ID3DXFont *iface, const char *text, INT count)
{
	INT length;
	if (!text)
		return D3DERR_INVALIDCALL;
	WCHAR *const wide = counted_wide(text, count, &length);
	const HRESULT result = wide ? font_preload_text_w(iface, wide, length) : E_OUTOFMEMORY;
	FREE(wide);
	return result;
}

/* Text in a rectangle. A line is a run of the text; tabs and the marks of keys are worked out as it is measured and drawn. */

typedef struct {
	const WCHAR *text;
	INT length;
	LONG width;
} text_line;

typedef struct {
	font *self;
	DWORD format;
	LONG tab;
	ID3DXSprite *sprite;
	D3DCOLOR color;
	HRESULT result;
} text_work;

static BOOL marks_key(const text_work *work, const WCHAR *text, INT left)
{
	return *text == '&' && !(work->format & DT_NOPREFIX) && left > 1;
}

/* Draws or only measures a run; the answer is its width. */
static LONG run_of(text_work *work, const WCHAR *text, INT length, LONG x, LONG y, BOOL draw)
{
	LONG width = 0, key_at = -1, key_width = 0;
	font *const self = work->self;
	while (length > 0) {
		if (*text == '\t' && work->format & DT_EXPANDTABS) {
			width = (width / work->tab + 1) * work->tab;
			++text;
			--length;
			continue;
		}
		const BOOL key = marks_key(work, text, length);
		if (key) {
			++text;
			--length;
		}
		/* As much as has no tab and no other mark in it. */
		INT part = 1;
		while (part < length && !(text[part] == '\t' && work->format & DT_EXPANDTABS) && !marks_key(work, text + part, length - part))
			++part;
		INT *const places = ALLOC(part * (sizeof *places + sizeof(WORD)));
		WORD *const indices = (WORD *)(places + part);
		SIZE size = {0, 0};
		if (!places) {
			work->result = E_OUTOFMEMORY;
			return width;
		}
		GetTextExtentExPointW(self->context, text, part, 0, NULL, places, &size);
		if (key && *text != '&') {
			key_at = width;
			key_width = places[0];
		}
		if (draw) {
			GetGlyphIndicesW(self->context, text, part, indices, 0);
			for (INT index = 0; index < part; ++index) {
				glyph *own;
				if (text[index] < ' ' || FAILED(find_glyph(self, indices[index], &own)) || IsRectEmpty(&own->box))
					continue;
				const D3DXVECTOR3 place = {(float)(x + width + (index ? places[index - 1] : 0) + own->place.x), (float)(y + own->place.y), 0};
				refresh_sheets(self);
				ID3DXSprite_Draw(work->sprite, self->sheets[own->sheet].texture, &own->box, NULL, &place, work->color);
			}
		}
		width += size.cx;
		text += part;
		length -= part;
		FREE(places);
	}
	if (draw && key_at >= 0 && !(work->format & DT_HIDEPREFIX)) {
		/* The line under a key: a stretch of the dash would not fit every width, so it is drawn as the font's own line of dashes. */
		const WCHAR low = '_';
		WORD index;
		glyph *own;
		GetGlyphIndicesW(self->context, &low, 1, &index, 0);
		if (SUCCEEDED(find_glyph(self, index, &own)) && !IsRectEmpty(&own->box)) {
			RECT box = own->box;
			const D3DXVECTOR3 place = {(float)(x + key_at), (float)(y + own->place.y), 0};
			box.right = MIN(box.right, box.left + key_width);
			refresh_sheets(self);
			ID3DXSprite_Draw(work->sprite, self->sheets[own->sheet].texture, &box, NULL, &place, work->color);
		}
	}
	return width;
}

/* The next line: up to its end in the text, or as many words as fit. */
static const WCHAR *next_line(text_work *work, const WCHAR *text, const WCHAR *end, LONG room, text_line *out)
{
	const BOOL single = (work->format & DT_SINGLELINE) != 0;
	const WCHAR *stop = text;
	while (stop < end && (single || (*stop != '\n' && *stop != '\r')))
		++stop;
	out->text = text;
	out->length = (INT)(stop - text);
	out->width = run_of(work, text, out->length, 0, 0, FALSE);
	if (!single && work->format & DT_WORDBREAK && out->width > room) {
		const WCHAR *fits = NULL;
		for (const WCHAR *at = text; at < stop; ++at) {
			if (*at != ' ' && *at != '\t')
				continue;
			if (at > text && run_of(work, text, (INT)(at - text), 0, 0, FALSE) > room)
				break;
			fits = at;
		}
		if (fits && fits > text) {
			out->length = (INT)(fits - text);
			out->width = run_of(work, text, out->length, 0, 0, FALSE);
			return fits + 1;
		}
		/* A word longer than the line stays whole, up to the next space. */
		const WCHAR *space = text;
		while (space < stop && *space != ' ')
			++space;
		if (space < stop) {
			out->length = (INT)(space - text);
			out->width = run_of(work, text, out->length, 0, 0, FALSE);
			return space + 1;
		}
	}
	if (stop < end && !single)
		stop += *stop == '\r' && stop + 1 < end && stop[1] == '\n' ? 2 : 1;
	return stop;
}

static INT WINAPI font_draw_w(ID3DXFont *iface, ID3DXSprite *sprite, const WCHAR *text, INT count, RECT *rect, DWORD format, D3DCOLOR color)
{
	font *const self = (font *)iface;
	const RECT none = {0, 0, 0, 0};
	if (!text || !count)
		return 0;
	if (count < 0)
		count = lstrlenW(text);
	if (!count)
		return 0;
	RECT box = rect ? *rect : none;
	if (!rect)
		format |= DT_NOCLIP;
	const LONG spacing = self->metrics.tmHeight + (format & DT_EXTERNALLEADING ? self->metrics.tmExternalLeading : 0);
	text_work work = {self, format, MAX(self->metrics.tmAveCharWidth * (LONG)(format & DT_TABSTOP ? MAX(format >> 8 & 255, 1) : 8), 1), sprite, color, D3D_OK};
	text_line *lines = NULL;
	UINT line_count = 0, room = 0;
	LONG widest = 0;
	for (const WCHAR *at = text, *const end = text + count; at < end && line_count < LONGEST_LINE; ++line_count) {
		if (line_count == room) {
			text_line *const more = grow(lines, (room = room ? room * 2 : 16) * sizeof *more);
			if (!more)
				break;
			lines = more;
		}
		at = next_line(&work, at, end, box.right - box.left, &lines[line_count]);
		widest = MAX(widest, lines[line_count].width);
	}
	const LONG height = (LONG)line_count * spacing;
	if (format & DT_SINGLELINE) {
		if (format & DT_VCENTER)
			box.top += (box.bottom - box.top - height) / 2;
		else if (format & DT_BOTTOM)
			box.top = box.bottom - height;
	}
	if (format & DT_CALCRECT) {
		if (rect) {
			const LONG wide = rect->right - rect->left;
			if (format & DT_CENTER)
				rect->left += (wide - widest) / 2;
			else if (format & DT_RIGHT)
				rect->left = rect->right - widest;
			rect->right = rect->left + widest;
			rect->top = box.top;
			rect->bottom = box.top + height;
		}
		FREE(lines);
		return height;
	}
	/* Without a sprite of the program's, one of the font's own draws at once. */
	const BOOL own = !sprite;
	if (own) {
		if (!self->sprite && FAILED(D3DXCreateSprite(self->device, &self->sprite))) {
			FREE(lines);
			return 0;
		}
		work.sprite = self->sprite;
		ID3DXSprite_Begin(work.sprite, D3DXSPRITE_ALPHABLEND | D3DXSPRITE_SORT_TEXTURE);
	}
	for (UINT index = 0; index < line_count; ++index) {
		const LONG free_width = box.right - box.left - lines[index].width;
		const LONG x = box.left + (format & DT_CENTER ? free_width / 2 : format & DT_RIGHT ? free_width : 0), y = box.top + (LONG)index * spacing;
		if (!(format & DT_NOCLIP) && y >= box.bottom)
			break;
		run_of(&work, lines[index].text, lines[index].length, x, y, TRUE);
	}
	if (own)
		ID3DXSprite_End(work.sprite);
	FREE(lines);
	return height;
}

static INT WINAPI font_draw_a(ID3DXFont *iface, ID3DXSprite *sprite, const char *text, INT count, RECT *rect, DWORD format, D3DCOLOR color)
{
	INT length;
	if (!text || !count)
		return 0;
	WCHAR *const wide = counted_wide(text, count, &length);
	const INT height = wide && length ? font_draw_w(iface, sprite, wide, length, rect, format, color) : 0;
	FREE(wide);
	return height;
}

static HRESULT WINAPI font_lost(ID3DXFont *iface)
{
	font *const self = (font *)iface;
	if (self->pool == D3DPOOL_DEFAULT)
		forget_glyphs(self);
	return self->sprite ? ID3DXSprite_OnLostDevice(self->sprite) : D3D_OK;
}

static HRESULT WINAPI font_reset(ID3DXFont *iface)
{
	(void)iface;
	return D3D_OK;
}

static ID3DXFontVtbl font_methods = {font_query, font_add, font_release, font_get_device, font_get_desc_a, font_get_desc_w, font_metrics_a,
	font_metrics_w, font_get_context, font_glyph_data, font_preload_characters, font_preload_glyphs, font_preload_text_a, font_preload_text_w,
	font_draw_a, font_draw_w, font_lost, font_reset};

HRESULT WINAPI D3DXCreateFontIndirectW(IDirect3DDevice9 *device, const D3DXFONT_DESCW *desc, ID3DXFont **out)
{
	IDirect3DDevice9Ex *extended;
	D3DCAPS9 caps;
	if (!device || !desc || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	font *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DXFont_iface.lpVtbl = &font_methods;
	self->references = 1;
	self->device = device;
	IDirect3DDevice9_AddRef(device);
	self->desc = *desc;
	self->desc.FaceName[LF_FACESIZE - 1] = 0;
	self->context = CreateCompatibleDC(NULL);
	self->font = CreateFontW(desc->Height, desc->Width, 0, 0, desc->Weight, desc->Italic, FALSE, FALSE, desc->CharSet, desc->OutputPrecision,
		CLIP_DEFAULT_PRECIS, desc->Quality, desc->PitchAndFamily, self->desc.FaceName);
	if (!self->context || !self->font) {
		font_free(self);
		return D3DXERR_INVALIDDATA;
	}
	SelectObject(self->context, self->font);
	SetTextAlign(self->context, TA_TOP | TA_LEFT);
	GetTextMetricsW(self->context, &self->metrics);
	/* The device's extended form keeps no textures of its own. */
	self->pool = D3DPOOL_MANAGED;
	if (SUCCEEDED(IDirect3DDevice9_QueryInterface(device, &IID_IDirect3DDevice9Ex, (void **)&extended))) {
		IDirect3DDevice9Ex_Release(extended);
		self->pool = D3DPOOL_DEFAULT;
		self->usage = D3DUSAGE_DYNAMIC;
	}
	self->format = D3DFMT_A8R8G8B8;
	IDirect3DDevice9_GetDeviceCaps(device, &caps);
	const UINT tall = (UINT)MAX(self->metrics.tmHeight, self->metrics.tmMaxCharWidth);
	for (self->sheet_size = 256; self->sheet_size < tall * 8 && self->sheet_size < 4096; self->sheet_size *= 2) {
	}
	self->sheet_size = MIN(self->sheet_size, caps.MaxTextureWidth ? MIN(caps.MaxTextureWidth, caps.MaxTextureHeight) : self->sheet_size);
	*out = &self->ID3DXFont_iface;
	return D3D_OK;
}

HRESULT WINAPI D3DXCreateFontIndirectA(IDirect3DDevice9 *device, const D3DXFONT_DESCA *desc, ID3DXFont **out)
{
	D3DXFONT_DESCW wide;
	if (!desc)
		return D3DERR_INVALIDCALL;
	memcpy(&wide, desc, FIELD_OFFSET(D3DXFONT_DESCA, FaceName));
	MultiByteToWideChar(CP_ACP, 0, desc->FaceName, -1, wide.FaceName, LF_FACESIZE);
	return D3DXCreateFontIndirectW(device, &wide, out);
}

HRESULT WINAPI D3DXCreateFontW(IDirect3DDevice9 *device, INT height, UINT width, UINT weight, UINT levels, BOOL italic, DWORD charset, DWORD precision,
	DWORD quality, DWORD pitch, const WCHAR *face, ID3DXFont **out)
{
	D3DXFONT_DESCW desc = {height, width, weight, levels, italic, (BYTE)charset, (BYTE)precision, (BYTE)quality, (BYTE)pitch, {0}};
	if (face)
		lstrcpynW(desc.FaceName, face, LF_FACESIZE);
	return D3DXCreateFontIndirectW(device, &desc, out);
}

HRESULT WINAPI D3DXCreateFontA(IDirect3DDevice9 *device, INT height, UINT width, UINT weight, UINT levels, BOOL italic, DWORD charset, DWORD precision,
	DWORD quality, DWORD pitch, const char *face, ID3DXFont **out)
{
	D3DXFONT_DESCA desc = {height, width, weight, levels, italic, (BYTE)charset, (BYTE)precision, (BYTE)quality, (BYTE)pitch, {0}};
	if (face)
		lstrcpynA(desc.FaceName, face, LF_FACESIZE);
	return D3DXCreateFontIndirectA(device, &desc, out);
}
