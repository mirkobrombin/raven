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
