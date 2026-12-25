/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Lines of any width and pattern, drawn as rectangles in the pixels of the viewport. */
#include "d3dx.h"

typedef struct {
	float x, y, z, w;
	D3DCOLOR color;
} point;

typedef struct {
	ID3DXLine ID3DXLine_iface;
	LONG references;
	IDirect3DDevice9 *device;
	IDirect3DStateBlock9 *before;
	DWORD pattern;
	float scale, width;
	BOOL smooth, plain, begun;
	point *points;
	UINT count, room;
} line;

static void line_free(line *self)
{
	if (self->before)
		IDirect3DStateBlock9_Release(self->before);
	IDirect3DDevice9_Release(self->device);
	FREE(self->points);
	FREE(self);
}
COUNTED(line, line, ID3DXLine)
DEVICE_OF(line, line, ID3DXLine)

static HRESULT WINAPI line_begin(ID3DXLine *iface)
{
	line *const self = (line *)iface;
	if (self->begun)
		return D3DERR_INVALIDCALL;
	const HRESULT result = IDirect3DDevice9_CreateStateBlock(self->device, D3DSBT_ALL, &self->before);
	if (FAILED(result))
		return result;
	static const DWORD states[][2] = {{D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD},
		{D3DRS_SRCBLEND, D3DBLEND_SRCALPHA}, {D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA}, {D3DRS_CLIPPING, TRUE}, {D3DRS_COLORWRITEENABLE, 15},
		{D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_LIGHTING, FALSE},
		{D3DRS_SHADEMODE, D3DSHADE_GOURAUD}, {D3DRS_SPECULARENABLE, FALSE}, {D3DRS_SRGBWRITEENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE},
		{D3DRS_ZENABLE, FALSE}, {D3DRS_ZWRITEENABLE, FALSE}, {D3DRS_SEPARATEALPHABLENDENABLE, FALSE}};
	for (size_t index = 0; index < COUNT(states); ++index)
		IDirect3DDevice9_SetRenderState(self->device, (D3DRENDERSTATETYPE)states[index][0], states[index][1]);
	IDirect3DDevice9_SetTexture(self->device, 0, NULL);
	IDirect3DDevice9_SetTextureStageState(self->device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
	IDirect3DDevice9_SetTextureStageState(self->device, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	IDirect3DDevice9_SetTextureStageState(self->device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
	IDirect3DDevice9_SetTextureStageState(self->device, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	IDirect3DDevice9_SetTextureStageState(self->device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	IDirect3DDevice9_SetVertexShader(self->device, NULL);
	IDirect3DDevice9_SetPixelShader(self->device, NULL);
	IDirect3DDevice9_SetFVF(self->device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
	self->begun = TRUE;
	return D3D_OK;
}

static HRESULT WINAPI line_end(ID3DXLine *iface)
{
	line *const self = (line *)iface;
	if (!self->begun)
		return D3DERR_INVALIDCALL;
	IDirect3DStateBlock9_Apply(self->before);
	IDirect3DStateBlock9_Release(self->before);
	self->before = NULL;
	self->begun = FALSE;
	return D3D_OK;
}

static BOOL add_point(line *self, float x, float y, float z, D3DCOLOR color)
{
	if (self->count == self->room) {
		const UINT room = self->room ? self->room * 2 : 96;
		point *const points = grow(self->points, room * sizeof *points);
		if (!points)
			return FALSE;
		self->points = points;
		self->room = room;
	}
	const point made = {x, y, z, 1, color};
	self->points[self->count++] = made;
	return TRUE;
}
