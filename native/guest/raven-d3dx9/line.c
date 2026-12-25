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

/* A rectangle along the line from one side to the other, whose two sides may differ in color. */
static BOOL add_band(line *self, const D3DXVECTOR3 *from, const D3DXVECTOR3 *to, float across_x, float across_y, float one, float other,
	D3DCOLOR one_color, D3DCOLOR other_color)
{
	const float ax = across_x * one, ay = across_y * one, bx = across_x * other, by = across_y * other;
	return add_point(self, from->x + ax, from->y + ay, from->z, one_color) && add_point(self, to->x + ax, to->y + ay, to->z, one_color) &&
		add_point(self, to->x + bx, to->y + by, to->z, other_color) && add_point(self, to->x + bx, to->y + by, to->z, other_color) &&
		add_point(self, from->x + bx, from->y + by, from->z, other_color) && add_point(self, from->x + ax, from->y + ay, from->z, one_color);
}

static BOOL add_line(line *self, const D3DXVECTOR3 *from, const D3DXVECTOR3 *to, D3DCOLOR color)
{
	const float dx = to->x - from->x, dy = to->y - from->y, length = root(dx * dx + dy * dy);
	if (!length)
		return TRUE;
	const float half = self->width / 2, x = -dy / length, y = dx / length;
	if (!self->smooth)
		return add_band(self, from, to, x, y, -half, half, color, color);
	/* The edges fade over a pixel. */
	const D3DCOLOR none = color & 0xffffff;
	const float inner = MAX(half - 0.5f, 0.0f), outer = half + 0.5f;
	return add_band(self, from, to, x, y, -inner, inner, color, color) && add_band(self, from, to, x, y, -outer, -inner, none, color) &&
		add_band(self, from, to, x, y, inner, outer, color, none);
}

/* The parts of a line where the pattern has a bit set; the pattern goes on from one line of a strip to the next. */
static BOOL add_patterned(line *self, const D3DXVECTOR3 *from, const D3DXVECTOR3 *to, D3DCOLOR color, float *travelled)
{
	const float dx = to->x - from->x, dy = to->y - from->y, length = root(dx * dx + dy * dy);
	if (self->pattern == 0xffffffff || !length || self->scale <= 0)
		return add_line(self, from, to, color);
	float place = 0;
	while (place < length) {
		/* As far as the bit stays what it is here. */
		const float unit = (*travelled + place) / self->scale;
		const UINT bit = (UINT)floor(unit);
		const BOOL shown = self->pattern >> (bit & 31) & 1;
		UINT next = bit + 1;
		while (next - bit < 32 && (self->pattern >> (next & 31) & 1) == (UINT)shown)
			++next;
		const float end = MIN(MAX(next * self->scale - *travelled, place + 0.01f), length);
		if (shown) {
			const float a = place / length, b = end / length, dz = to->z - from->z;
			const D3DXVECTOR3 start = {from->x + a * dx, from->y + a * dy, from->z + a * dz}, stop = {from->x + b * dx, from->y + b * dy, from->z + b * dz};
			if (!add_line(self, &start, &stop, color))
				return FALSE;
		}
		place = end;
	}
	*travelled = (float)fmod(*travelled + length, 32 * self->scale);
	return TRUE;
}

static HRESULT draw_points(ID3DXLine *iface, const D3DXVECTOR3 *places, DWORD count, D3DCOLOR color)
{
	line *const self = (line *)iface;
	const BOOL own = !self->begun;
	float travelled = 0;
	if (own) {
		const HRESULT begun = line_begin(iface);
		if (FAILED(begun))
			return begun;
	}
	self->count = 0;
	HRESULT result = D3D_OK;
	for (DWORD index = 0; index + 1 < count && SUCCEEDED(result); ++index)
		/* A place behind the camera has no depth inside the view. */
		if (places[index].z >= 0 && places[index + 1].z >= 0 && !add_patterned(self, &places[index], &places[index + 1], color, &travelled))
			result = E_OUTOFMEMORY;
	if (SUCCEEDED(result) && self->count)
		result = IDirect3DDevice9_DrawPrimitiveUP(self->device, D3DPT_TRIANGLELIST, self->count / 3, self->points, sizeof *self->points);
	if (own)
		line_end(iface);
	return result;
}

static HRESULT WINAPI line_draw(ID3DXLine *iface, const D3DXVECTOR2 *list, DWORD count, D3DCOLOR color)
{
	if (!list || count < 2)
		return D3DERR_INVALIDCALL;
	D3DXVECTOR3 *const places = ALLOC(count * sizeof *places);
	if (!places)
		return E_OUTOFMEMORY;
	for (DWORD index = 0; index < count; ++index) {
		places[index].x = list[index].x;
		places[index].y = list[index].y;
	}
	const HRESULT result = draw_points(iface, places, count, color);
	FREE(places);
	return result;
}

static HRESULT WINAPI line_draw_transform(ID3DXLine *iface, const D3DXVECTOR3 *list, DWORD count, const D3DXMATRIX *transform, D3DCOLOR color)
{
	D3DVIEWPORT9 viewport;
	if (!list || count < 2 || !transform)
		return D3DERR_INVALIDCALL;
	D3DXVECTOR3 *const places = ALLOC(count * sizeof *places);
	if (!places)
		return E_OUTOFMEMORY;
	IDirect3DDevice9_GetViewport(((line *)iface)->device, &viewport);
	for (DWORD index = 0; index < count; ++index) {
		D3DXVECTOR4 whole;
		D3DXVec3Transform(&whole, &list[index], transform);
		places[index].z = -1;
		if (whole.w > 0) {
			places[index].x = viewport.X + (1 + whole.x / whole.w) * viewport.Width / 2;
			places[index].y = viewport.Y + (1 - whole.y / whole.w) * viewport.Height / 2;
			places[index].z = MIN(MAX(whole.z / whole.w, 0.0f), 1.0f);
		}
	}
	const HRESULT result = draw_points(iface, places, count, color);
	FREE(places);
	return result;
}

static HRESULT WINAPI line_set_pattern(ID3DXLine *iface, DWORD pattern)
{
	((line *)iface)->pattern = pattern;
	return D3D_OK;
}

static DWORD WINAPI line_get_pattern(ID3DXLine *iface)
{
	return ((line *)iface)->pattern;
}

static HRESULT WINAPI line_set_scale(ID3DXLine *iface, FLOAT scale)
{
	((line *)iface)->scale = scale;
	return D3D_OK;
}

static FLOAT WINAPI line_get_scale(ID3DXLine *iface)
{
	return ((line *)iface)->scale;
}

static HRESULT WINAPI line_set_width(ID3DXLine *iface, FLOAT width)
{
	if (width <= 0)
		return D3DERR_INVALIDCALL;
	((line *)iface)->width = width;
	return D3D_OK;
}

static FLOAT WINAPI line_get_width(ID3DXLine *iface)
{
	return ((line *)iface)->width;
}

static HRESULT WINAPI line_set_smooth(ID3DXLine *iface, BOOL smooth)
{
	((line *)iface)->smooth = smooth;
	return D3D_OK;
}

static BOOL WINAPI line_get_smooth(ID3DXLine *iface)
{
	return ((line *)iface)->smooth;
}

static HRESULT WINAPI line_set_plain(ID3DXLine *iface, BOOL plain)
{
	((line *)iface)->plain = plain;
	return D3D_OK;
}

static BOOL WINAPI line_get_plain(ID3DXLine *iface)
{
	return ((line *)iface)->plain;
}

static HRESULT WINAPI line_nothing(ID3DXLine *iface)
{
	(void)iface;
	return D3D_OK;
}

static ID3DXLineVtbl line_methods = {line_query, line_add, line_release, line_get_device, line_begin, line_draw, line_draw_transform, line_set_pattern,
	line_get_pattern, line_set_scale, line_get_scale, line_set_width, line_get_width, line_set_smooth, line_get_smooth, line_set_plain, line_get_plain,
	line_end, line_nothing, line_nothing};

HRESULT WINAPI D3DXCreateLine(IDirect3DDevice9 *device, ID3DXLine **out)
{
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	line *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DXLine_iface.lpVtbl = &line_methods;
	self->references = 1;
	self->device = device;
	self->pattern = 0xffffffff;
	self->scale = self->width = 1;
	IDirect3DDevice9_AddRef(device);
	*out = &self->ID3DXLine_iface;
	return D3D_OK;
}
