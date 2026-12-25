/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Fonts: the system draws each glyph once into a sheet of them, and text is sprites of its parts. */
#include "d3dx.h"

enum { BUCKETS = 256, LONGEST_LINE = 1 << 16 };

typedef struct glyph {
	struct glyph *next;
	UINT index, sheet;
	RECT box;
	POINT place;
} glyph;

typedef struct {
	IDirect3DTexture9 *texture;
	UINT x, y, tallest;
	BOOL changed;
} sheet;

typedef struct {
	ID3DXFont ID3DXFont_iface;
	LONG references;
	IDirect3DDevice9 *device;
	D3DXFONT_DESCW desc;
	TEXTMETRICW metrics;
	HDC context;
	HFONT font;
	D3DFORMAT format;
	D3DPOOL pool;
	DWORD usage;
	UINT sheet_size;
	sheet *sheets;
	UINT sheet_count;
	glyph *glyphs[BUCKETS];
	ID3DXSprite *sprite;
} font;

static void forget_glyphs(font *self)
{
	for (UINT bucket = 0; bucket < BUCKETS; ++bucket)
		while (self->glyphs[bucket]) {
			glyph *const own = self->glyphs[bucket];
			self->glyphs[bucket] = own->next;
			FREE(own);
		}
	for (UINT index = 0; index < self->sheet_count; ++index)
		IDirect3DTexture9_Release(self->sheets[index].texture);
	FREE(self->sheets);
	self->sheets = NULL;
	self->sheet_count = 0;
}

static void font_free(font *self)
{
	forget_glyphs(self);
	if (self->sprite)
		ID3DXSprite_Release(self->sprite);
	if (self->context)
		DeleteDC(self->context);
	if (self->font)
		DeleteObject(self->font);
	IDirect3DDevice9_Release(self->device);
	FREE(self);
}
COUNTED(font, font, ID3DXFont)
DEVICE_OF(font, font, ID3DXFont)

static HRESULT WINAPI font_get_desc_a(ID3DXFont *iface, D3DXFONT_DESCA *out)
{
	const font *const self = (font *)iface;
	if (!out)
		return D3DERR_INVALIDCALL;
	memcpy(out, &self->desc, FIELD_OFFSET(D3DXFONT_DESCA, FaceName));
	WideCharToMultiByte(CP_ACP, 0, self->desc.FaceName, -1, out->FaceName, LF_FACESIZE, NULL, NULL);
	return D3D_OK;
}

static HRESULT WINAPI font_get_desc_w(ID3DXFont *iface, D3DXFONT_DESCW *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = ((font *)iface)->desc;
	return D3D_OK;
}

static BOOL WINAPI font_metrics_a(ID3DXFont *iface, TEXTMETRICA *out)
{
	return GetTextMetricsA(((font *)iface)->context, out);
}

static BOOL WINAPI font_metrics_w(ID3DXFont *iface, TEXTMETRICW *out)
{
	return GetTextMetricsW(((font *)iface)->context, out);
}
