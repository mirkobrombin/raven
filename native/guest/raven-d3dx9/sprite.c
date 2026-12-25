/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Sprites: textured rectangles gathered between Begin and End and drawn together, those of one texture in one call where they may be. */
#include "d3dx.h"

typedef struct {
	float x, y, z;
	D3DCOLOR color;
	float u, v;
} corner;

typedef struct {
	IDirect3DTexture9 *texture;
	corner corners[4];
	float depth;
	UINT order;
} piece;

typedef struct {
	ID3DXSprite ID3DXSprite_iface;
	LONG references;
	IDirect3DDevice9 *device;
	IDirect3DStateBlock9 *before;
	D3DXMATRIX transform, view;
	DWORD flags;
	BOOL begun;
	piece *pieces;
	UINT count, room;
	D3DCAPS9 caps;
} sprite;

static void forget_pieces(sprite *self)
{
	for (UINT index = 0; index < self->count; ++index)
		if (!(self->flags & D3DXSPRITE_DO_NOT_ADDREF_TEXTURE))
			IDirect3DTexture9_Release(self->pieces[index].texture);
	self->count = 0;
}

static void sprite_free(sprite *self)
{
	forget_pieces(self);
	if (self->before)
		IDirect3DStateBlock9_Release(self->before);
	IDirect3DDevice9_Release(self->device);
	FREE(self->pieces);
	FREE(self);
}
COUNTED(sprite, sprite, ID3DXSprite)
DEVICE_OF(sprite, sprite, ID3DXSprite)

static HRESULT WINAPI sprite_get_transform(ID3DXSprite *iface, D3DXMATRIX *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = ((sprite *)iface)->transform;
	return D3D_OK;
}

static HRESULT WINAPI sprite_set_transform(ID3DXSprite *iface, const D3DXMATRIX *transform)
{
	if (!transform)
		return D3DERR_INVALIDCALL;
	((sprite *)iface)->transform = *transform;
	return D3D_OK;
}

/* Where the camera is, for sprites that face it or are drawn by their distance. */
static HRESULT WINAPI sprite_set_view(ID3DXSprite *iface, const D3DXMATRIX *world, const D3DXMATRIX *view)
{
	sprite *const self = (sprite *)iface;
	D3DXMatrixIdentity(&self->view);
	if (world)
		self->view = *world;
	if (view)
		D3DXMatrixMultiply(&self->view, &self->view, view);
	return D3D_OK;
}

static HRESULT WINAPI sprite_set_view_right(ID3DXSprite *iface, const D3DXMATRIX *world, const D3DXMATRIX *view)
{
	sprite_set_view(iface, world, view);
	/* Depth grows away from the camera in both forms from here on. */
	for (int row = 0; row < 4; ++row)
		((sprite *)iface)->view.m[row][2] = -((sprite *)iface)->view.m[row][2];
	return D3D_OK;
}

static void set_states(const sprite *self)
{
	const BOOL blended = (self->flags & D3DXSPRITE_ALPHABLEND) != 0;
	const DWORD states[][2] = {{D3DRS_ALPHABLENDENABLE, blended}, {D3DRS_ALPHATESTENABLE, blended && self->caps.AlphaCmpCaps & D3DPCMPCAPS_GREATER},
		{D3DRS_ALPHAFUNC, D3DCMP_GREATER}, {D3DRS_ALPHAREF, 0}, {D3DRS_BLENDOP, D3DBLENDOP_ADD}, {D3DRS_CLIPPING, TRUE}, {D3DRS_CLIPPLANEENABLE, 0},
		{D3DRS_COLORWRITEENABLE, 15}, {D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA}, {D3DRS_SRCBLEND, D3DBLEND_SRCALPHA},
		{D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1}, {D3DRS_ENABLEADAPTIVETESSELLATION, FALSE}, {D3DRS_FILLMODE, D3DFILL_SOLID},
		{D3DRS_FOGENABLE, FALSE}, {D3DRS_INDEXEDVERTEXBLENDENABLE, FALSE}, {D3DRS_LIGHTING, FALSE}, {D3DRS_RANGEFOGENABLE, FALSE},
		{D3DRS_SEPARATEALPHABLENDENABLE, FALSE}, {D3DRS_SHADEMODE, D3DSHADE_GOURAUD}, {D3DRS_SPECULARENABLE, FALSE},
		{D3DRS_SRGBWRITEENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE}, {D3DRS_VERTEXBLEND, FALSE}, {D3DRS_WRAP0, 0}};
	for (size_t index = 0; index < COUNT(states); ++index)
		IDirect3DDevice9_SetRenderState(self->device, (D3DRENDERSTATETYPE)states[index][0], states[index][1]);
	static const DWORD stages[][3] = {{0, D3DTSS_COLOROP, D3DTOP_MODULATE}, {0, D3DTSS_COLORARG1, D3DTA_TEXTURE}, {0, D3DTSS_COLORARG2, D3DTA_DIFFUSE},
		{0, D3DTSS_ALPHAOP, D3DTOP_MODULATE}, {0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE}, {0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE},
		{0, D3DTSS_TEXCOORDINDEX, 0}, {0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE}, {1, D3DTSS_COLOROP, D3DTOP_DISABLE},
		{1, D3DTSS_ALPHAOP, D3DTOP_DISABLE}};
	for (size_t index = 0; index < COUNT(stages); ++index)
		IDirect3DDevice9_SetTextureStageState(self->device, stages[index][0], (D3DTEXTURESTAGESTATETYPE)stages[index][1], stages[index][2]);
	const BOOL sharp = self->caps.MaxAnisotropy > 1 && self->caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC;
	const DWORD samplers[][2] = {{D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP}, {D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP},
		{D3DSAMP_MAGFILTER, D3DTEXF_LINEAR}, {D3DSAMP_MINFILTER, sharp ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR},
		{D3DSAMP_MIPFILTER, D3DTEXF_LINEAR}, {D3DSAMP_MAXMIPLEVEL, 0}, {D3DSAMP_MIPMAPLODBIAS, 0}, {D3DSAMP_SRGBTEXTURE, 0},
		{D3DSAMP_MAXANISOTROPY, sharp ? self->caps.MaxAnisotropy : 1}};
	for (size_t index = 0; index < COUNT(samplers); ++index)
		IDirect3DDevice9_SetSamplerState(self->device, 0, (D3DSAMPLERSTATETYPE)samplers[index][0], samplers[index][1]);
	IDirect3DDevice9_SetVertexShader(self->device, NULL);
	IDirect3DDevice9_SetPixelShader(self->device, NULL);
	IDirect3DDevice9_SetFVF(self->device, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	if (self->flags & D3DXSPRITE_OBJECTSPACE)
		return;
	/* Positions are pixels of the viewport, whose centers lie half a pixel in. */
	D3DVIEWPORT9 viewport;
	D3DXMATRIX matrix;
	IDirect3DDevice9_GetViewport(self->device, &viewport);
	D3DXMatrixIdentity(&matrix);
	IDirect3DDevice9_SetTransform(self->device, D3DTS_WORLD, &matrix);
	IDirect3DDevice9_SetTransform(self->device, D3DTS_VIEW, &matrix);
	D3DXMatrixOrthoOffCenterLH(&matrix, viewport.X + 0.5f, viewport.X + viewport.Width + 0.5f, viewport.Y + viewport.Height + 0.5f, viewport.Y + 0.5f,
		viewport.MinZ, viewport.MaxZ);
	IDirect3DDevice9_SetTransform(self->device, D3DTS_PROJECTION, &matrix);
}

static HRESULT WINAPI sprite_begin(ID3DXSprite *iface, DWORD flags)
{
	sprite *const self = (sprite *)iface;
	if (self->begun || flags > 0x1ff)
		return D3DERR_INVALIDCALL;
	self->flags = flags;
	if (!(flags & D3DXSPRITE_DONOTSAVESTATE)) {
		HRESULT result = D3D_OK;
		if (self->before)
			result = IDirect3DStateBlock9_Capture(self->before);
		else
			result = IDirect3DDevice9_CreateStateBlock(self->device, D3DSBT_ALL, &self->before);
		if (FAILED(result))
			return result;
	}
	if (!(flags & D3DXSPRITE_DONOTMODIFY_RENDERSTATE))
		set_states(self);
	self->begun = TRUE;
	return D3D_OK;
}
