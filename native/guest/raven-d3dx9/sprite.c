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

static HRESULT WINAPI sprite_draw(ID3DXSprite *iface, IDirect3DTexture9 *texture, const RECT *rect, const D3DXVECTOR3 *center,
	const D3DXVECTOR3 *position, D3DCOLOR color)
{
	sprite *const self = (sprite *)iface;
	D3DSURFACE_DESC desc;
	if (!texture || !self->begun)
		return D3DERR_INVALIDCALL;
	if (self->count == self->room) {
		const UINT room = self->room ? self->room * 2 : 32;
		piece *const pieces = grow(self->pieces, room * sizeof *pieces);
		if (!pieces)
			return E_OUTOFMEMORY;
		self->pieces = pieces;
		self->room = room;
	}
	const HRESULT result = IDirect3DTexture9_GetLevelDesc(texture, 0, &desc);
	if (FAILED(result))
		return result;
	const RECT whole = {0, 0, (LONG)desc.Width, (LONG)desc.Height}, part = rect ? *rect : whole;
	const D3DXVECTOR3 none = {0, 0, 0}, *const middle = center ? center : &none, *const at = position ? position : &none;
	piece *const own = &self->pieces[self->count];
	own->texture = texture;
	own->order = self->count++;
	if (!(self->flags & D3DXSPRITE_DO_NOT_ADDREF_TEXTURE))
		IDirect3DTexture9_AddRef(texture);
	for (int index = 0; index < 4; ++index) {
		const BOOL right = index == 1 || index == 2, bottom = index > 1;
		const float across = (right ? part.right - part.left : 0) - middle->x, down = (bottom ? part.bottom - part.top : 0) - middle->y;
		D3DXVECTOR3 place = {across, down, -middle->z};
		if (self->flags & D3DXSPRITE_BILLBOARD) {
			/* The camera's own right and up, seen from the space of the sprites. */
			const D3DXMATRIX *const view = &self->view;
			place.x = view->m[0][0] * across - view->m[0][1] * down;
			place.y = view->m[1][0] * across - view->m[1][1] * down;
			place.z = view->m[2][0] * across - view->m[2][1] * down;
		}
		place.x += at->x;
		place.y += at->y;
		place.z += at->z;
		D3DXVec3TransformCoord(&place, &place, &self->transform);
		corner *const out = &own->corners[index];
		out->x = place.x;
		out->y = place.y;
		out->z = place.z;
		out->color = color;
		out->u = (float)(right ? part.right : part.left) / desc.Width;
		out->v = (float)(bottom ? part.bottom : part.top) / desc.Height;
	}
	D3DXVECTOR3 depth;
	D3DXVec3TransformCoord(&depth, at, &self->transform);
	if (self->flags & D3DXSPRITE_OBJECTSPACE)
		D3DXVec3TransformCoord(&depth, &depth, &self->view);
	own->depth = depth.z;
	return D3D_OK;
}

static BOOL comes_after(const piece *a, const piece *b, DWORD flags)
{
	if (flags & (D3DXSPRITE_SORT_DEPTH_FRONTTOBACK | D3DXSPRITE_SORT_DEPTH_BACKTOFRONT) && a->depth != b->depth)
		return (flags & D3DXSPRITE_SORT_DEPTH_FRONTTOBACK) ? a->depth > b->depth : a->depth < b->depth;
	if (flags & D3DXSPRITE_SORT_TEXTURE && a->texture != b->texture)
		return a->texture > b->texture;
	return a->order > b->order;
}

/* By merging, so that a program of many sprites does not wait. */
static void sort_pieces(piece *pieces, piece *room, UINT count, DWORD flags)
{
	if (count < 2)
		return;
	const UINT half = count / 2;
	sort_pieces(pieces, room, half, flags);
	sort_pieces(pieces + half, room, count - half, flags);
	memcpy(room, pieces, half * sizeof *room);
	for (UINT left = 0, right = half, place = 0; left < half; ++place)
		pieces[place] = right < count && comes_after(&room[left], &pieces[right], flags) ? pieces[right++] : room[left++];
}

static HRESULT WINAPI sprite_flush(ID3DXSprite *iface)
{
	enum { AT_ONCE = 4096 };
	sprite *const self = (sprite *)iface;
	HRESULT result = D3D_OK;
	if (!self->begun)
		return D3DERR_INVALIDCALL;
	if (!self->count)
		return D3D_OK;
	if (self->flags & (D3DXSPRITE_SORT_TEXTURE | D3DXSPRITE_SORT_DEPTH_FRONTTOBACK | D3DXSPRITE_SORT_DEPTH_BACKTOFRONT)) {
		piece *const room = ALLOC(self->count * sizeof *room);
		if (!room)
			return E_OUTOFMEMORY;
		sort_pieces(self->pieces, room, self->count, self->flags);
		FREE(room);
	}
	corner *const corners = ALLOC(MIN(self->count, AT_ONCE) * 6 * sizeof *corners);
	if (!corners)
		return E_OUTOFMEMORY;
	for (UINT first = 0, last; first < self->count; first = last) {
		static const BYTE order[6] = {0, 1, 2, 2, 3, 0};
		for (last = first; last < self->count && last - first < AT_ONCE && self->pieces[last].texture == self->pieces[first].texture; ++last)
			for (int index = 0; index < 6; ++index)
				corners[(last - first) * 6 + index] = self->pieces[last].corners[order[index]];
		IDirect3DDevice9_SetTexture(self->device, 0, (IDirect3DBaseTexture9 *)self->pieces[first].texture);
		const HRESULT drawn = IDirect3DDevice9_DrawPrimitiveUP(self->device, D3DPT_TRIANGLELIST, (last - first) * 2, corners, sizeof *corners);
		if (FAILED(drawn))
			result = drawn;
	}
	FREE(corners);
	forget_pieces(self);
	return result;
}

static HRESULT WINAPI sprite_end(ID3DXSprite *iface)
{
	sprite *const self = (sprite *)iface;
	const HRESULT result = sprite_flush(iface);
	if (!self->begun)
		return result;
	if (!(self->flags & D3DXSPRITE_DONOTSAVESTATE) && self->before)
		IDirect3DStateBlock9_Apply(self->before);
	self->begun = FALSE;
	return result;
}

static HRESULT WINAPI sprite_lost(ID3DXSprite *iface)
{
	sprite *const self = (sprite *)iface;
	forget_pieces(self);
	if (self->before)
		IDirect3DStateBlock9_Release(self->before);
	self->before = NULL;
	self->begun = FALSE;
	return D3D_OK;
}

static HRESULT WINAPI sprite_reset(ID3DXSprite *iface)
{
	(void)iface;
	return D3D_OK;
}

static ID3DXSpriteVtbl sprite_methods = {sprite_query, sprite_add, sprite_release, sprite_get_device, sprite_get_transform, sprite_set_transform,
	sprite_set_view_right, sprite_set_view, sprite_begin, sprite_draw, sprite_flush, sprite_end, sprite_lost, sprite_reset};

HRESULT WINAPI D3DXCreateSprite(IDirect3DDevice9 *device, ID3DXSprite **out)
{
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	sprite *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DXSprite_iface.lpVtbl = &sprite_methods;
	self->references = 1;
	self->device = device;
	IDirect3DDevice9_AddRef(device);
	IDirect3DDevice9_GetDeviceCaps(device, &self->caps);
	D3DXMatrixIdentity(&self->transform);
	D3DXMatrixIdentity(&self->view);
	*out = &self->ID3DXSprite_iface;
	return D3D_OK;
}
