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
