/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Fonts of Direct3D 10: a text is a sprite for each of its letters, placed on the pixels of the first viewport. */
#include "helper.h"

#if DIRECT3D == 10
#include "drawing.h"
#include "../raven-d3dx9/lettering.h"

typedef struct {
	ID3DX10Font ID3DX10Font_iface;
	LONG references;
	ID3D10Device *device;
	lettering letters;
	ID3DX10Sprite *sprite;
	ID3D10BlendState *blend;
	ID3D10DepthStencilState *depth;
} font;

static HRESULT add_sheet(void *owner, UINT size, UINT levels, void **out)
{
	const font *const self = owner;
	const D3D10_TEXTURE2D_DESC desc = {size, size, levels, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D10_USAGE_DEFAULT, D3D10_BIND_SHADER_RESOURCE, 0, 0};
	D3D10_SUBRESOURCE_DATA data[16] = {{0}};
	ID3D10Texture2D *texture;
	DWORD *const empty = levels <= COUNT(data) ? ALLOC((size_t)size * size * sizeof *empty) : NULL;
	if (!empty)
		return E_OUTOFMEMORY;
	for (UINT index = 0; index < size * size; ++index)
		empty[index] = 0xffffff;
	for (UINT level = 0; level < levels; ++level)
		data[level] = (D3D10_SUBRESOURCE_DATA){empty, (size >> level) * sizeof *empty, 0};
	HRESULT result = CALL(self->device, CreateTexture2D, &desc, data, &texture);
	FREE(empty);
	if (FAILED(result))
		return result;
	result = CALL(self->device, CreateShaderResourceView, (ID3D10Resource *)texture, NULL, (ID3D10ShaderResourceView **)out);
	CALL(texture, Release);
	return result;
}

/* The colors are white, so that the order of the channels makes no difference. */
static HRESULT fill_box(void *owner, void *sheet, UINT level, const RECT *box, const DWORD *pixels)
{
	const font *const self = owner;
	const D3D10_BOX part = {box->left, box->top, 0, box->right, box->bottom, 1};
	ID3D10Resource *texture;
	CALL((ID3D10ShaderResourceView *)sheet, GetResource, &texture);
	CALL(self->device, UpdateSubresource, texture, level, &part, pixels, (box->right - box->left) * sizeof *pixels, 0);
	CALL(texture, Release);
	return S_OK;
}

static void release_sheet(void *sheet)
{
	CALL((ID3D10ShaderResourceView *)sheet, Release);
}

static const sheet_methods sheets = {add_sheet, fill_box, release_sheet};

static void font_free(font *self)
{
	lettering_close(&self->letters);
	if (self->sprite)
		CALL(self->sprite, Release);
	if (self->blend)
		CALL(self->blend, Release);
	if (self->depth)
		CALL(self->depth, Release);
	CALL(self->device, Release);
	FREE(self);
}
COUNTED(font, font, ID3DX10Font)

static HRESULT WINAPI font_get_device(ID3DX10Font *iface, ID3D10Device **out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = ((font *)iface)->device;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI font_get_desc_a(ID3DX10Font *iface, font_desc_a *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	lettering_describe(&((font *)iface)->letters, out);
	return S_OK;
}

static HRESULT WINAPI font_get_desc_w(ID3DX10Font *iface, font_desc_w *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = ((font *)iface)->letters.desc;
	return S_OK;
}

static BOOL WINAPI font_metrics_a(ID3DX10Font *iface, TEXTMETRICA *out)
{
	return GetTextMetricsA(((font *)iface)->letters.context, out);
}

static BOOL WINAPI font_metrics_w(ID3DX10Font *iface, TEXTMETRICW *out)
{
	return GetTextMetricsW(((font *)iface)->letters.context, out);
}

static HDC WINAPI font_get_context(ID3DX10Font *iface)
{
	return ((font *)iface)->letters.context;
}

static HRESULT WINAPI font_glyph_data(ID3DX10Font *iface, UINT index, ID3D10ShaderResourceView **texture, RECT *box, POINT *place)
{
	void *sheet;
	const HRESULT result = lettering_glyph(&((font *)iface)->letters, index, &sheet, box, place);
	if (SUCCEEDED(result) && texture) {
		*texture = sheet;
		if (sheet)
			CALL(*texture, AddRef);
	}
	return result;
}

static HRESULT WINAPI font_preload_characters(ID3DX10Font *iface, UINT first, UINT last)
{
	return lettering_ready_characters(&((font *)iface)->letters, first, last);
}

static HRESULT WINAPI font_preload_glyphs(ID3DX10Font *iface, UINT first, UINT last)
{
	return lettering_ready_glyphs(&((font *)iface)->letters, first, last);
}

static HRESULT WINAPI font_preload_text_a(ID3DX10Font *iface, const char *text, INT count)
{
	return lettering_ready_text(&((font *)iface)->letters, text, FALSE, count);
}

static HRESULT WINAPI font_preload_text_w(ID3DX10Font *iface, const WCHAR *text, INT count)
{
	return lettering_ready_text(&((font *)iface)->letters, text, TRUE, count);
}

typedef struct {
	ID3DX10Sprite *sprite;
	D3DXCOLOR color;
	float height, size;
} painter;

static void paint_letter(void *context, void *sheet, const RECT *from, const RECT *to, const RECT *whole)
{
	const painter *const self = context;
	const float width = (float)(to->right - to->left), height = (float)(to->bottom - to->top);
	sprite_piece piece = {.TexCoord = {(float)from->left / self->size, (float)from->top / self->size}, .TexSize = {width / self->size, height / self->size},
		.ColorModulate = self->color, .pTexture = sheet};
	(void)whole;
	D3DXMatrixScaling(&piece.matWorld, width, height, 1);
	piece.matWorld.m[3][0] = (float)(to->left + to->right) / 2;
	piece.matWorld.m[3][1] = self->height - (float)(to->top + to->bottom) / 2;
	piece.matWorld.m[3][2] = 0.5f;
	CALL(self->sprite, DrawSpritesBuffered, &piece, 1);
}

/* A pixel of the viewport is one unit, and the rows go up from its lower side. */
static void set_projection(font *self, ID3DX10Sprite *sprite, float *height)
{
	D3D10_VIEWPORT port = {0};
	UINT count = 1;
	D3DXMATRIX seen;
	CALL(self->device, RSGetViewports, &count, &port);
	const float wide = (float)port.Width, high = (float)port.Height;
	D3DXMatrixIdentity(&seen);
	seen.m[0][0] = 2 / wide;
	seen.m[1][1] = 2 / high;
	seen.m[2][2] = 1 / 0.9f;
	seen.m[3][0] = -1 - 2 * (float)port.TopLeftX / wide;
	seen.m[3][1] = -1 - 2 * (float)port.TopLeftY / high;
	seen.m[3][2] = -0.1f / 0.9f;
	CALL(sprite, SetProjectionTransform, &seen);
	*height = high;
}

static INT draw_text(font *self, ID3DX10Sprite *sprite, const void *text, BOOL wide, INT count, RECT *rect, UINT format, D3DXCOLOR color)
{
	static const float factor[4] = {0};
	painter one = {sprite, color, 0, (float)self->letters.sheet_size};
	const BOOL draws = text && !(format & DT_CALCRECT) && lettering_takes(format), own = draws && !sprite;
	if (own) {
		if (!self->sprite && FAILED(D3DX10CreateSprite(self->device, 0, &self->sprite)))
			return 0;
		one.sprite = self->sprite;
		CALL(one.sprite, Begin, SPRITE_SORT_TEXTURE);
	}
	if (draws) {
		set_projection(self, one.sprite, &one.height);
		CALL(self->device, OMSetBlendState, self->blend, factor, 0xffffffff);
		CALL(self->device, OMSetDepthStencilState, self->depth, 0);
	}
	const INT height = lettering_draw(&self->letters, text, wide, count, rect, format, paint_letter, &one);
	if (own)
		CALL(one.sprite, End);
	return height;
}

static INT WINAPI font_draw_a(ID3DX10Font *iface, ID3DX10Sprite *sprite, const char *text, INT count, RECT *rect, UINT format, D3DXCOLOR color)
{
	return draw_text((font *)iface, sprite, text, FALSE, count, rect, format, color);
}

static INT WINAPI font_draw_w(ID3DX10Font *iface, ID3DX10Sprite *sprite, const WCHAR *text, INT count, RECT *rect, UINT format, D3DXCOLOR color)
{
	return draw_text((font *)iface, sprite, text, TRUE, count, rect, format, color);
}

static const ID3DX10FontVtbl font_methods = {font_query, font_add, font_release, font_get_device, font_get_desc_a, font_get_desc_w, font_metrics_a, font_metrics_w,
	font_get_context, font_glyph_data, font_preload_characters, font_preload_glyphs, font_preload_text_a, font_preload_text_w, font_draw_a, font_draw_w};

HRESULT WINAPI D3DX10CreateFontIndirectW(ID3D10Device *device, const font_desc_w *desc, ID3DX10Font **out)
{
	const D3D10_BLEND_DESC blend = {.BlendEnable = {TRUE}, .SrcBlend = D3D10_BLEND_SRC_ALPHA, .DestBlend = D3D10_BLEND_INV_SRC_ALPHA, .BlendOp = D3D10_BLEND_OP_ADD,
		.SrcBlendAlpha = D3D10_BLEND_ONE, .DestBlendAlpha = D3D10_BLEND_ONE, .BlendOpAlpha = D3D10_BLEND_OP_ADD, .RenderTargetWriteMask = {15}};
	const D3D10_DEPTH_STENCILOP_DESC keep = {D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP, D3D10_COMPARISON_ALWAYS};
	const D3D10_DEPTH_STENCIL_DESC depth = {.DepthFunc = D3D10_COMPARISON_ALWAYS, .FrontFace = keep, .BackFace = keep};
	if (!device || !desc || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	font *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DX10Font_iface.lpVtbl = &font_methods;
	self->references = 1;
	self->device = device;
	CALL(device, AddRef);
	HRESULT result = lettering_open(&self->letters, desc, &sheets, self);
	if (SUCCEEDED(result))
		result = CALL(device, CreateBlendState, &blend, &self->blend);
	if (SUCCEEDED(result))
		result = CALL(device, CreateDepthStencilState, &depth, &self->depth);
	if (FAILED(result)) {
		font_free(self);
		return result;
	}
	*out = &self->ID3DX10Font_iface;
	return S_OK;
}

HRESULT WINAPI D3DX10CreateFontIndirectA(ID3D10Device *device, const font_desc_a *desc, ID3DX10Font **out)
{
	font_desc_w wide;
	if (!desc)
		return D3DERR_INVALIDCALL;
	lettering_widen(desc, &wide);
	return D3DX10CreateFontIndirectW(device, &wide, out);
}

HRESULT WINAPI D3DX10CreateFontW(ID3D10Device *device, INT height, UINT width, UINT weight, UINT levels, BOOL italic, UINT charset, UINT precision,
	UINT quality, UINT pitch, const WCHAR *face, ID3DX10Font **out)
{
	font_desc_w desc = {height, width, weight, levels, italic, (BYTE)charset, (BYTE)precision, (BYTE)quality, (BYTE)pitch, {0}};
	if (face)
		lstrcpynW(desc.FaceName, face, LF_FACESIZE);
	return D3DX10CreateFontIndirectW(device, &desc, out);
}

HRESULT WINAPI D3DX10CreateFontA(ID3D10Device *device, INT height, UINT width, UINT weight, UINT levels, BOOL italic, UINT charset, UINT precision,
	UINT quality, UINT pitch, const char *face, ID3DX10Font **out)
{
	font_desc_a desc = {height, width, weight, levels, italic, (BYTE)charset, (BYTE)precision, (BYTE)quality, (BYTE)pitch, {0}};
	if (face)
		lstrcpynA(desc.FaceName, face, LF_FACESIZE);
	return D3DX10CreateFontIndirectA(device, &desc, out);
}
#endif
