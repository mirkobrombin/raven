/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The surfaces and textures of Direct3D 9, whose pixels pass through a surface in the program's memory. */
#include "interop.h"

static const pixel_format formats[] = {
	{D3DFMT_A8R8G8B8, 0x8058, 0x80e1, GL_UNSIGNED_BYTE, 4}, {D3DFMT_X8R8G8B8, 0x8058, 0x80e1, GL_UNSIGNED_BYTE, 4},
	{D3DFMT_A8B8G8R8, 0x8058, GL_RGBA, GL_UNSIGNED_BYTE, 4}, {D3DFMT_X8B8G8R8, 0x8058, GL_RGBA, GL_UNSIGNED_BYTE, 4},
	{D3DFMT_A2B10G10R10, 0x8059, GL_RGBA, 0x8368, 4}, {D3DFMT_A2R10G10B10, 0x8059, 0x80e1, 0x8368, 4},
	{D3DFMT_A16B16G16R16F, 0x881a, GL_RGBA, 0x140b, 8}, {D3DFMT_A16B16G16R16, 0x805b, GL_RGBA, GL_UNSIGNED_SHORT, 8},
	{D3DFMT_A32B32G32R32F, 0x8814, GL_RGBA, GL_FLOAT, 16}, {D3DFMT_G32R32F, 0x8230, 0x8227, GL_FLOAT, 8},
	{D3DFMT_G16R16F, 0x822f, 0x8227, 0x140b, 4}, {D3DFMT_G16R16, 0x822c, 0x8227, GL_UNSIGNED_SHORT, 4}, {D3DFMT_R32F, 0x822e, GL_RED, GL_FLOAT, 4},
	{D3DFMT_R16F, 0x822d, GL_RED, 0x140b, 2},
};

static IDirect3DSurface9 *surface_of(const object *of) { return (IDirect3DSurface9 *)of->resource; }

/* The first level of a texture stands for it. A surface whose pixels cannot be fetched is copied to a target of its own first. */
static BOOL open_nine(device *self, object *of)
{
	IDirect3DTexture9 *texture;
	IDirect3DSurface9 *surface;
	D3DSURFACE_DESC about;
	UINT index = 0;
	if (of->type == GL_NONE)
		return FALSE;
	if (SUCCEEDED(IUnknown_QueryInterface(of->resource, &IID_IDirect3DTexture9, (void **)&texture))) {
		const HRESULT status = IDirect3DTexture9_GetSurfaceLevel(texture, 0, &surface);
		IDirect3DTexture9_Release(texture);
		if (FAILED(status))
			return FALSE;
	} else if (FAILED(IUnknown_QueryInterface(of->resource, &IID_IDirect3DSurface9, (void **)&surface)))
		return FALSE;
	IUnknown_Release(of->resource);
	of->resource = (IUnknown *)surface;
	if (FAILED(IDirect3DSurface9_GetDesc(surface, &about)) || about.Pool != D3DPOOL_DEFAULT || about.MultiSampleType != D3DMULTISAMPLE_NONE)
		return FALSE;
	while (index < ARRAYSIZE(formats) && formats[index].direct != (UINT)about.Format)
		++index;
	if (index == ARRAYSIZE(formats))
		return FALSE;
	of->format = &formats[index];
	of->width = about.Width;
	of->height = about.Height;
	of->slices = of->levels = 1;
	if (!(about.Usage & D3DUSAGE_RENDERTARGET) && FAILED(IDirect3DDevice9_CreateRenderTarget(self->nine, about.Width, about.Height, about.Format,
			D3DMULTISAMPLE_NONE, 0, FALSE, (IDirect3DSurface9 **)&of->between, NULL)))
		return FALSE;
	return SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface(self->nine, about.Width, about.Height, about.Format, D3DPOOL_SYSTEMMEM,
		(IDirect3DSurface9 **)&of->copy, NULL));
}

static void close_nine(object *of)
{
	if (of->copy)
		IUnknown_Release(of->copy);
	if (of->between)
		IUnknown_Release(of->between);
}

static BOOL fetch_nine(object *of)
{
	IDirect3DDevice9 *const nine = of->owner->nine;
	IDirect3DSurface9 *from = surface_of(of);
	if (of->between) {
		if (FAILED(IDirect3DDevice9_StretchRect(nine, from, NULL, (IDirect3DSurface9 *)of->between, NULL, D3DTEXF_NONE)))
			return FALSE;
		from = (IDirect3DSurface9 *)of->between;
	}
	return SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(nine, from, (IDirect3DSurface9 *)of->copy));
}

static BOOL store_nine(object *of)
{
	return SUCCEEDED(IDirect3DDevice9_UpdateSurface(of->owner->nine, (IDirect3DSurface9 *)of->copy, NULL, surface_of(of), NULL));
}

static BOOL map_nine(object *of, UINT level, UINT slice, BOOL write, rows *out)
{
	D3DLOCKED_RECT locked;
	(void)level, (void)slice;
	if (FAILED(IDirect3DSurface9_LockRect((IDirect3DSurface9 *)of->copy, &locked, NULL, write ? 0 : D3DLOCK_READONLY)))
		return FALSE;
	out->bits = locked.pBits;
	out->pitch = (UINT)locked.Pitch;
	return TRUE;
}

static void unmap_nine(object *of, UINT level, UINT slice)
{
	(void)level, (void)slice;
	IDirect3DSurface9_UnlockRect((IDirect3DSurface9 *)of->copy);
}

const direct direct_nine = {open_nine, close_nine, fetch_nine, store_nine, map_nine, unmap_nine};
