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
