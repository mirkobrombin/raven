/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Drawing into a surface of any kind, and into the images of what is all around a point. */
#include "d3dx.h"

/* What a device draws into, kept while something else takes its place. */
typedef struct {
	IDirect3DSurface9 *target, *depth;
	D3DVIEWPORT9 viewport;
} place_drawn;

static void keep_place(IDirect3DDevice9 *device, place_drawn *out)
{
	memset(out, 0, sizeof *out);
	IDirect3DDevice9_GetRenderTarget(device, 0, &out->target);
	IDirect3DDevice9_GetDepthStencilSurface(device, &out->depth);
	IDirect3DDevice9_GetViewport(device, &out->viewport);
}

static void return_place(IDirect3DDevice9 *device, place_drawn *kept)
{
	if (kept->target)
		IDirect3DDevice9_SetRenderTarget(device, 0, kept->target);
	IDirect3DDevice9_SetDepthStencilSurface(device, kept->depth);
	IDirect3DDevice9_SetViewport(device, &kept->viewport);
	if (kept->target)
		IDirect3DSurface9_Release(kept->target);
	if (kept->depth)
		IDirect3DSurface9_Release(kept->depth);
	memset(kept, 0, sizeof *kept);
}

static void drop(void *object)
{
	IUnknown **const at = object;
	if (*at)
		IUnknown_Release(*at);
	*at = NULL;
}

typedef struct {
	ID3DXRenderToSurface ID3DXRenderToSurface_iface;
	LONG references;
	IDirect3DDevice9 *device;
	D3DXRTS_DESC desc;
	IDirect3DSurface9 *destination, *target, *depth;
	place_drawn before;
	BOOL begun;
} to_surface;

static void to_surface_free(to_surface *self)
{
	drop(&self->destination);
	drop(&self->target);
	drop(&self->depth);
	IDirect3DDevice9_Release(self->device);
	FREE(self);
}
COUNTED(to_surface, to_surface, ID3DXRenderToSurface)
DEVICE_OF(to_surface, to_surface, ID3DXRenderToSurface)

static HRESULT WINAPI to_surface_get_desc(ID3DXRenderToSurface *iface, D3DXRTS_DESC *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = ((to_surface *)iface)->desc;
	return D3D_OK;
}

static HRESULT WINAPI to_surface_begin(ID3DXRenderToSurface *iface, IDirect3DSurface9 *surface, const D3DVIEWPORT9 *viewport)
{
	to_surface *const self = (to_surface *)iface;
	D3DSURFACE_DESC desc;
	if (!surface || self->begun || FAILED(IDirect3DSurface9_GetDesc(surface, &desc)) || desc.Format != self->desc.Format ||
		desc.Width != self->desc.Width || desc.Height != self->desc.Height)
		return D3DERR_INVALIDCALL;
	const D3DVIEWPORT9 whole = {0, 0, desc.Width, desc.Height, 0, 1};
	if (viewport && (viewport->X > desc.Width || viewport->Y > desc.Height || viewport->Width > desc.Width - viewport->X ||
		viewport->Height > desc.Height - viewport->Y))
		return D3DERR_INVALIDCALL;
	HRESULT result = D3D_OK;
	IDirect3DSurface9 *target = surface;
	if (!(desc.Usage & D3DUSAGE_RENDERTARGET)) {
		if (!self->target)
			result = IDirect3DDevice9_CreateRenderTarget(self->device, desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &self->target, NULL);
		if (FAILED(result))
			return result;
		target = self->target;
	}
	if (self->desc.DepthStencil && !self->depth)
		result = IDirect3DDevice9_CreateDepthStencilSurface(self->device, desc.Width, desc.Height, self->desc.DepthStencilFormat, desc.MultiSampleType,
			desc.MultiSampleQuality, TRUE, &self->depth, NULL);
	if (FAILED(result))
		return result;
	keep_place(self->device, &self->before);
	result = IDirect3DDevice9_SetRenderTarget(self->device, 0, target);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_SetDepthStencilSurface(self->device, self->depth);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_SetViewport(self->device, viewport ? viewport : &whole);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_BeginScene(self->device);
	if (FAILED(result)) {
		return_place(self->device, &self->before);
		return result;
	}
	self->destination = surface;
	IDirect3DSurface9_AddRef(surface);
	self->begun = TRUE;
	return D3D_OK;
}

static HRESULT WINAPI to_surface_end(ID3DXRenderToSurface *iface, DWORD filter)
{
	to_surface *const self = (to_surface *)iface;
	if (!self->begun)
		return D3DERR_INVALIDCALL;
	HRESULT result = IDirect3DDevice9_EndScene(self->device);
	return_place(self->device, &self->before);
	D3DSURFACE_DESC desc;
	IDirect3DSurface9_GetDesc(self->destination, &desc);
	if (SUCCEEDED(result) && !(desc.Usage & D3DUSAGE_RENDERTARGET))
		result = D3DXLoadSurfaceFromSurface(self->destination, NULL, NULL, self->target, NULL, NULL, filter, 0);
	drop(&self->destination);
	self->begun = FALSE;
	return result;
}

static HRESULT WINAPI to_surface_lost(ID3DXRenderToSurface *iface)
{
	to_surface *const self = (to_surface *)iface;
	drop(&self->target);
	drop(&self->depth);
	return D3D_OK;
}

static HRESULT WINAPI to_surface_reset(ID3DXRenderToSurface *iface)
{
	(void)iface;
	return D3D_OK;
}

HRESULT WINAPI D3DXCreateRenderToSurface(IDirect3DDevice9 *device, UINT width, UINT height, D3DFORMAT format, BOOL depth, D3DFORMAT depth_format,
	ID3DXRenderToSurface **out)
{
	static ID3DXRenderToSurfaceVtbl methods = {to_surface_query, to_surface_add, to_surface_release, to_surface_get_device, to_surface_get_desc,
		to_surface_begin, to_surface_end, to_surface_lost, to_surface_reset};
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	to_surface *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	const D3DXRTS_DESC desc = {width, height, format, depth, depth ? depth_format : D3DFMT_UNKNOWN};
	self->ID3DXRenderToSurface_iface.lpVtbl = &methods;
	self->references = 1;
	self->device = device;
	self->desc = desc;
	IDirect3DDevice9_AddRef(device);
	*out = &self->ID3DXRenderToSurface_iface;
	return D3D_OK;
}

/* What lies around a point is drawn as six images; the round forms are made of them when all six are there. */

enum around { AROUND_NOTHING, AROUND_CUBE, AROUND_SPHERE, AROUND_HALVES, AROUND_PARABOLAS };

typedef struct {
	ID3DXRenderToEnvMap ID3DXRenderToEnvMap_iface;
	LONG references;
	IDirect3DDevice9 *device;
	D3DXRTE_DESC desc;
	enum around form;
	IDirect3DCubeTexture9 *cube;
	IDirect3DTexture9 *flat[2];
	ID3DXRenderToSurface *renderer;
	BOOL face_begun;
} to_around;

static void around_forget(to_around *self)
{
	drop(&self->cube);
	drop(&self->flat[0]);
	drop(&self->flat[1]);
	self->form = AROUND_NOTHING;
}

static void around_free(to_around *self)
{
	around_forget(self);
	drop(&self->renderer);
	IDirect3DDevice9_Release(self->device);
	FREE(self);
}
COUNTED(to_around, around, ID3DXRenderToEnvMap)
DEVICE_OF(to_around, around, ID3DXRenderToEnvMap)

static HRESULT WINAPI around_get_desc(ID3DXRenderToEnvMap *iface, D3DXRTE_DESC *out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = ((to_around *)iface)->desc;
	return D3D_OK;
}

static HRESULT around_begin(to_around *self, enum around form, IDirect3DCubeTexture9 *cube, IDirect3DTexture9 *first, IDirect3DTexture9 *second)
{
	if (self->form != AROUND_NOTHING || (form == AROUND_CUBE ? !cube : !first && !second))
		return D3DERR_INVALIDCALL;
	if (cube) {
		self->cube = cube;
		IDirect3DCubeTexture9_AddRef(cube);
	} else {
		const HRESULT result = IDirect3DDevice9_CreateCubeTexture(self->device, self->desc.Size, 1, D3DUSAGE_RENDERTARGET, self->desc.Format,
			D3DPOOL_DEFAULT, &self->cube, NULL);
		if (FAILED(result))
			return result;
		self->flat[0] = first;
		self->flat[1] = second;
		for (int index = 0; index < 2; ++index)
			if (self->flat[index])
				IDirect3DTexture9_AddRef(self->flat[index]);
	}
	self->form = form;
	return D3D_OK;
}

static HRESULT WINAPI around_begin_cube(ID3DXRenderToEnvMap *iface, IDirect3DCubeTexture9 *cube)
{
	return around_begin((to_around *)iface, AROUND_CUBE, cube, NULL, NULL);
}

static HRESULT WINAPI around_begin_sphere(ID3DXRenderToEnvMap *iface, IDirect3DTexture9 *texture)
{
	return around_begin((to_around *)iface, AROUND_SPHERE, NULL, texture, NULL);
}

static HRESULT WINAPI around_begin_halves(ID3DXRenderToEnvMap *iface, IDirect3DTexture9 *front, IDirect3DTexture9 *back)
{
	return around_begin((to_around *)iface, AROUND_HALVES, NULL, front, back);
}

static HRESULT WINAPI around_begin_parabolas(ID3DXRenderToEnvMap *iface, IDirect3DTexture9 *front, IDirect3DTexture9 *back)
{
	return around_begin((to_around *)iface, AROUND_PARABOLAS, NULL, front, back);
}

static HRESULT finish_face(to_around *self, DWORD filter)
{
	if (!self->face_begun)
		return D3D_OK;
	self->face_begun = FALSE;
	return ID3DXRenderToSurface_EndScene(self->renderer, filter);
}

static HRESULT WINAPI around_face(ID3DXRenderToEnvMap *iface, D3DCUBEMAP_FACES face, DWORD filter)
{
	to_around *const self = (to_around *)iface;
	IDirect3DSurface9 *surface;
	if (self->form == AROUND_NOTHING || (UINT)face > 5)
		return D3DERR_INVALIDCALL;
	HRESULT result = finish_face(self, filter);
	if (SUCCEEDED(result))
		result = IDirect3DCubeTexture9_GetCubeMapSurface(self->cube, face, 0, &surface);
	if (FAILED(result))
		return result;
	result = ID3DXRenderToSurface_BeginScene(self->renderer, surface, NULL);
	self->face_begun = SUCCEEDED(result);
	IDirect3DSurface9_Release(surface);
	return result;
}

/* The direction a place of a round image shows, by the form of the image; no answer outside the circle. */
static BOOL direction_at(enum around form, BOOL back, float u, float v, D3DXVECTOR3 *out)
{
	const float square = u * u + v * v;
	if (square > 1)
		return FALSE;
	const float side = back ? -1 : 1;
	if (form == AROUND_SPHERE) {
		/* What a mirror ball seen from the front reflects. */
		const float z = root(1 - square);
		out->x = 2 * z * u;
		out->y = 2 * z * v;
		out->z = 1 - 2 * z * z;
	} else if (form == AROUND_HALVES) {
		out->x = u;
		out->y = v;
		out->z = side * root(1 - square);
	} else {
		out->x = 2 * u / (1 + square);
		out->y = 2 * v / (1 + square);
		out->z = side * (1 - square) / (1 + square);
	}
	return TRUE;
}

static UINT face_of(const D3DXVECTOR3 *d, float *u, float *v)
{
	const float x = d->x < 0 ? -d->x : d->x, y = d->y < 0 ? -d->y : d->y, z = d->z < 0 ? -d->z : d->z;
	if (x >= y && x >= z) {
		*u = (d->x > 0 ? -d->z : d->z) / x;
		*v = -d->y / x;
		return d->x > 0 ? 0 : 1;
	}
	if (y >= z) {
		*u = d->x / y;
		*v = (d->y > 0 ? d->z : -d->z) / y;
		return d->y > 0 ? 2 : 3;
	}
	*u = (d->z > 0 ? d->x : -d->x) / z;
	*v = -d->y / z;
	return d->z > 0 ? 4 : 5;
}

static HRESULT make_round(to_around *self, IDirect3DTexture9 *texture, BOOL back, D3DXVECTOR4 *const faces[6])
{
	const UINT size = self->desc.Size;
	IDirect3DSurface9 *surface;
	D3DSURFACE_DESC desc;
	HRESULT result = IDirect3DTexture9_GetSurfaceLevel(texture, 0, &surface);
	if (FAILED(result))
		return result;
	IDirect3DSurface9_GetDesc(surface, &desc);
	D3DXVECTOR4 *const pixels = ALLOC((size_t)desc.Width * desc.Height * sizeof *pixels);
	for (UINT y = 0; pixels && y < desc.Height; ++y)
		for (UINT x = 0; x < desc.Width; ++x) {
			D3DXVECTOR3 direction;
			float u, v;
			if (!direction_at(self->form, back, (2 * x + 1.0f) / desc.Width - 1, 1 - (2 * y + 1.0f) / desc.Height, &direction))
				continue;
			const UINT face = face_of(&direction, &u, &v);
			const float column = MIN(MAX((u + 1) * size / 2 - 0.5f, 0.0f), size - 1.0f), row = MIN(MAX((v + 1) * size / 2 - 0.5f, 0.0f), size - 1.0f);
			const UINT left = (UINT)column, top = (UINT)row, right = MIN(left + 1, size - 1), bottom = MIN(top + 1, size - 1);
			const float a = column - left, b = row - top, weights[4] = {(1 - a) * (1 - b), a * (1 - b), (1 - a) * b, a * b};
			const D3DXVECTOR4 *const corners[4] = {faces[face] + (size_t)top * size + left, faces[face] + (size_t)top * size + right,
				faces[face] + (size_t)bottom * size + left, faces[face] + (size_t)bottom * size + right};
			float *const value = (float *)(pixels + (size_t)y * desc.Width + x);
			for (int corner = 0; corner < 4; ++corner)
				for (int part = 0; part < 4; ++part)
					value[part] += weights[corner] * ((const float *)corners[corner])[part];
		}
	const RECT whole = {0, 0, (LONG)desc.Width, (LONG)desc.Height};
	result = pixels ? D3DXLoadSurfaceFromMemory(surface, NULL, NULL, pixels, D3DFMT_A32B32G32R32F, desc.Width * sizeof *pixels, NULL, &whole,
		D3DX_FILTER_NONE, 0) : E_OUTOFMEMORY;
	FREE(pixels);
	IDirect3DSurface9_Release(surface);
	return result;
}

static HRESULT WINAPI around_end(ID3DXRenderToEnvMap *iface, DWORD filter)
{
	to_around *const self = (to_around *)iface;
	if (self->form == AROUND_NOTHING)
		return D3DERR_INVALIDCALL;
	HRESULT result = finish_face(self, filter);
	if (self->form == AROUND_CUBE) {
		if (SUCCEEDED(result) && IDirect3DCubeTexture9_GetLevelCount(self->cube) > 1)
			result = D3DXFilterTexture((IDirect3DBaseTexture9 *)self->cube, NULL, 0, filter);
		around_forget(self);
		return result;
	}
	const UINT size = self->desc.Size;
	D3DXVECTOR4 *const room = ALLOC((size_t)size * size * 6 * sizeof *room), *faces[6];
	if (!room)
		result = E_OUTOFMEMORY;
	for (UINT face = 0; SUCCEEDED(result) && face < 6; ++face) {
		opened from;
		faces[face] = room + (size_t)face * size * size;
		result = open_level((IDirect3DBaseTexture9 *)self->cube, face, 0, FALSE, &from);
		if (FAILED(result))
			break;
		for (UINT y = 0; y < size; ++y)
			read_pixels(&from.view, y, 0, faces[face] + (size_t)y * size);
		close_opened(&from);
	}
	for (int index = 0; SUCCEEDED(result) && index < 2; ++index)
		if (self->flat[index]) {
			result = make_round(self, self->flat[index], index, faces);
			if (SUCCEEDED(result) && IDirect3DTexture9_GetLevelCount(self->flat[index]) > 1)
				result = D3DXFilterTexture((IDirect3DBaseTexture9 *)self->flat[index], NULL, 0, filter);
		}
	FREE(room);
	around_forget(self);
	return result;
}

static HRESULT WINAPI around_lost(ID3DXRenderToEnvMap *iface)
{
	return ID3DXRenderToSurface_OnLostDevice(((to_around *)iface)->renderer);
}

static HRESULT WINAPI around_reset(ID3DXRenderToEnvMap *iface)
{
	(void)iface;
	return D3D_OK;
}

HRESULT WINAPI D3DXCreateRenderToEnvMap(IDirect3DDevice9 *device, UINT size, UINT levels, D3DFORMAT format, BOOL depth, D3DFORMAT depth_format,
	ID3DXRenderToEnvMap **out)
{
	static ID3DXRenderToEnvMapVtbl methods = {around_query, around_add, around_release, around_get_device, around_get_desc, around_begin_cube,
		around_begin_sphere, around_begin_halves, around_begin_parabolas, around_face, around_end, around_lost, around_reset};
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	HRESULT result = D3DXCheckTextureRequirements(device, &size, &size, &levels, D3DUSAGE_RENDERTARGET, &format, D3DPOOL_DEFAULT);
	if (FAILED(result))
		return result;
	to_around *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	const D3DXRTE_DESC desc = {size, levels, format, depth, depth ? depth_format : D3DFMT_UNKNOWN};
	result = D3DXCreateRenderToSurface(device, size, size, format, depth, depth_format, &self->renderer);
	if (FAILED(result)) {
		FREE(self);
		return result;
	}
	self->ID3DXRenderToEnvMap_iface.lpVtbl = &methods;
	self->references = 1;
	self->device = device;
	self->desc = desc;
	IDirect3DDevice9_AddRef(device);
	*out = &self->ID3DXRenderToEnvMap_iface;
	return D3D_OK;
}
