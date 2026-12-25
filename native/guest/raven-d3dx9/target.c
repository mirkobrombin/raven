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
