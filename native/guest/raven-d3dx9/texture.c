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

HRESULT open_volume(IDirect3DVolume9 *volume, const D3DBOX *box, BOOL writes, opened *out)
{
	D3DVOLUME_DESC desc;
	D3DLOCKED_BOX locked;
	memset(out, 0, sizeof *out);
	HRESULT result = IDirect3DVolume9_GetDesc(volume, &desc);
	if (FAILED(result))
		return result;
	const D3DBOX whole = {0, 0, desc.Width, desc.Height, 0, desc.Depth};
	if (!box)
		box = &whole;
	if (box->Right < box->Left || box->Bottom < box->Top || box->Back < box->Front || box->Right > desc.Width || box->Bottom > desc.Height ||
		box->Back > desc.Depth)
		return D3DERR_INVALIDCALL;
	picture *const view = &out->view;
	view->format = format_of(desc.Format);
	if (!view->format)
		return E_NOTIMPL;
	result = IDirect3DVolume9_LockBox(volume, &locked, NULL, writes ? 0 : D3DLOCK_READONLY);
	if (FAILED(result))
		return result;
	view->x = box->Left;
	view->y = box->Top;
	view->z = box->Front;
	view->width = box->Right - box->Left;
	view->height = box->Bottom - box->Top;
	view->depth = box->Back - box->Front;
	view->whole_width = desc.Width;
	view->whole_height = desc.Height;
	view->bits = locked.pBits;
	view->row_pitch = locked.RowPitch;
	view->slice_pitch = locked.SlicePitch;
	out->volume = volume;
	out->writes = writes;
	IDirect3DVolume9_AddRef(volume);
	return D3D_OK;
}

HRESULT open_level(IDirect3DBaseTexture9 *texture, UINT face, UINT level, BOOL writes, opened *out)
{
	const D3DRESOURCETYPE type = IDirect3DBaseTexture9_GetType(texture);
	IDirect3DSurface9 *surface = NULL;
	IDirect3DVolume9 *volume = NULL;
	HRESULT result = D3DERR_INVALIDCALL;
	if (type == D3DRTYPE_TEXTURE)
		result = IDirect3DTexture9_GetSurfaceLevel((IDirect3DTexture9 *)texture, level, &surface);
	else if (type == D3DRTYPE_CUBETEXTURE)
		result = IDirect3DCubeTexture9_GetCubeMapSurface((IDirect3DCubeTexture9 *)texture, (D3DCUBEMAP_FACES)face, level, &surface);
	else if (type == D3DRTYPE_VOLUMETEXTURE)
		result = IDirect3DVolumeTexture9_GetVolumeLevel((IDirect3DVolumeTexture9 *)texture, level, &volume);
	if (FAILED(result))
		return result;
	result = surface ? open_surface(surface, NULL, writes, out) : open_volume(volume, NULL, writes, out);
	if (surface)
		IDirect3DSurface9_Release(surface);
	if (volume)
		IDirect3DVolume9_Release(volume);
	return result;
}

HRESULT close_opened(opened *level)
{
	HRESULT result = D3D_OK;
	if (level->volume) {
		result = IDirect3DVolume9_UnlockBox(level->volume);
		IDirect3DVolume9_Release(level->volume);
	}
	if (level->surface) {
		result = IDirect3DSurface9_UnlockRect(level->copy ? level->copy : level->surface);
		IDirect3DDevice9 *device;
		if (level->copy && level->writes && SUCCEEDED(result = IDirect3DSurface9_GetDevice(level->surface, &device))) {
			/* Whole blocks travel, up to the edge. */
			const picture *const view = &level->view;
			const UINT unit = view->format->kind == PIXEL_BLOCK ? 3 : view->format->kind == PIXEL_PAIR ? 1 : 0;
			const RECT rect = {(LONG)(view->x & ~unit), (LONG)(view->y & ~unit), (LONG)MIN((view->x + view->width + unit) & ~unit, view->whole_width),
				(LONG)MIN((view->y + view->height + unit) & ~unit, view->whole_height)};
			const POINT place = {rect.left, rect.top};
			result = IDirect3DDevice9_UpdateSurface(device, level->copy, &rect, level->surface, &place);
			IDirect3DDevice9_Release(device);
		}
		if (level->copy)
			IDirect3DSurface9_Release(level->copy);
		IDirect3DSurface9_Release(level->surface);
	}
	return result;
}

static DWORD way_of(DWORD filter)
{
	return filter == D3DX_DEFAULT ? DEFAULT_WAY : filter;
}
