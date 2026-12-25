/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Surfaces, volumes and textures filled from memory, files and each other, and saved. */
#include "d3dx.h"

#define DEFAULT_WAY (D3DX_FILTER_TRIANGLE | D3DX_FILTER_DITHER)

static BOOL within(const RECT *rect, UINT width, UINT height)
{
	return rect->left >= 0 && rect->top >= 0 && rect->right >= rect->left && rect->bottom >= rect->top && (UINT)rect->right <= width &&
		(UINT)rect->bottom <= height;
}

/* A surface the processor cannot reach is read through a copy in system memory, and written through one. */
static HRESULT copy_for(IDirect3DSurface9 *surface, const D3DSURFACE_DESC *desc, BOOL read, IDirect3DSurface9 **out)
{
	IDirect3DDevice9 *device;
	IDirect3DSurface9 *copy = NULL, *plain = NULL;
	HRESULT result = IDirect3DSurface9_GetDevice(surface, &device);
	if (FAILED(result))
		return result;
	result = IDirect3DDevice9_CreateOffscreenPlainSurface(device, desc->Width, desc->Height, desc->Format, D3DPOOL_SYSTEMMEM, &copy, NULL);
	if (SUCCEEDED(result) && read) {
		if (desc->MultiSampleType != D3DMULTISAMPLE_NONE) {
			result = IDirect3DDevice9_CreateRenderTarget(device, desc->Width, desc->Height, desc->Format, D3DMULTISAMPLE_NONE, 0, FALSE, &plain, NULL);
			if (SUCCEEDED(result))
				result = IDirect3DDevice9_StretchRect(device, surface, NULL, plain, NULL, D3DTEXF_NONE);
		}
		if (SUCCEEDED(result))
			result = IDirect3DDevice9_GetRenderTargetData(device, plain ? plain : surface, copy);
	}
	if (plain)
		IDirect3DSurface9_Release(plain);
	IDirect3DDevice9_Release(device);
	if (FAILED(result) && copy) {
		IDirect3DSurface9_Release(copy);
		copy = NULL;
	}
	*out = copy;
	return result;
}

HRESULT open_surface(IDirect3DSurface9 *surface, const RECT *rect, BOOL writes, opened *out)
{
	D3DSURFACE_DESC desc;
	D3DLOCKED_RECT locked;
	memset(out, 0, sizeof *out);
	HRESULT result = IDirect3DSurface9_GetDesc(surface, &desc);
	if (FAILED(result))
		return result;
	const RECT whole = {0, 0, (LONG)desc.Width, (LONG)desc.Height};
	if (!rect)
		rect = &whole;
	if (!within(rect, desc.Width, desc.Height))
		return D3DERR_INVALIDCALL;
	picture *const view = &out->view;
	view->format = format_of(desc.Format);
	if (!view->format)
		return E_NOTIMPL;
	view->x = rect->left;
	view->y = rect->top;
	view->width = rect->right - rect->left;
	view->height = rect->bottom - rect->top;
	view->depth = 1;
	view->whole_width = desc.Width;
	view->whole_height = desc.Height;
	out->writes = writes;
	result = IDirect3DSurface9_LockRect(surface, &locked, NULL, writes ? 0 : D3DLOCK_READONLY);
	if (FAILED(result)) {
		const BOOL target = (desc.Usage & D3DUSAGE_RENDERTARGET) != 0;
		if (!writes && !target)
			return result;
		/* A part of a render target is written over what is there; elsewhere only the part goes back. */
		result = copy_for(surface, &desc, target, &out->copy);
		if (SUCCEEDED(result))
			result = IDirect3DSurface9_LockRect(out->copy, &locked, NULL, 0);
		if (FAILED(result)) {
			if (out->copy)
				IDirect3DSurface9_Release(out->copy);
			return result;
		}
	}
	out->surface = surface;
	IDirect3DSurface9_AddRef(surface);
	view->bits = locked.pBits;
	view->row_pitch = locked.Pitch;
	return D3D_OK;
}
