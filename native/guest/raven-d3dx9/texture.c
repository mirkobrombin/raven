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

/* Copies into what was opened and closes it. */
static HRESULT fill(opened *to, const picture *from, const PALETTEENTRY *palette, DWORD filter, D3DCOLOR key)
{
	to->view.palette = palette;
	const HRESULT result = copy_picture(&to->view, from, way_of(filter), key), closed = close_opened(to);
	return FAILED(result) ? result : closed;
}

/* Surfaces and volumes from memory. */

HRESULT WINAPI D3DXLoadSurfaceFromMemory(IDirect3DSurface9 *surface, const PALETTEENTRY *palette, const RECT *rect, const void *memory,
	D3DFORMAT format, UINT pitch, const PALETTEENTRY *own_palette, const RECT *own_rect, DWORD filter, D3DCOLOR key)
{
	if (!surface || !memory || !own_rect)
		return D3DERR_INVALIDCALL;
	if (format == D3DFMT_UNKNOWN || own_rect->left < 0 || own_rect->top < 0 || own_rect->right < own_rect->left || own_rect->bottom < own_rect->top)
		return E_FAIL;
	const picture from = {format_of(format), (BYTE *)memory, pitch, 0, own_rect->left, own_rect->top, 0, own_rect->right - own_rect->left,
		own_rect->bottom - own_rect->top, 1, own_rect->right, own_rect->bottom, own_palette};
	opened to;
	if (!from.format)
		return E_NOTIMPL;
	const HRESULT result = open_surface(surface, rect, TRUE, &to);
	return FAILED(result) ? result : fill(&to, &from, palette, filter, key);
}

HRESULT WINAPI D3DXLoadVolumeFromMemory(IDirect3DVolume9 *volume, const PALETTEENTRY *palette, const D3DBOX *box, const void *memory,
	D3DFORMAT format, UINT row_pitch, UINT slice_pitch, const PALETTEENTRY *own_palette, const D3DBOX *own_box, DWORD filter, D3DCOLOR key)
{
	if (!volume || !memory || !own_box)
		return D3DERR_INVALIDCALL;
	if (format == D3DFMT_UNKNOWN || own_box->Right <= own_box->Left || own_box->Bottom <= own_box->Top || own_box->Back <= own_box->Front)
		return E_FAIL;
	const picture from = {format_of(format), (BYTE *)memory, row_pitch, slice_pitch, own_box->Left, own_box->Top, own_box->Front,
		own_box->Right - own_box->Left, own_box->Bottom - own_box->Top, own_box->Back - own_box->Front, own_box->Right, own_box->Bottom, own_palette};
	opened to;
	if (!from.format)
		return E_NOTIMPL;
	const HRESULT result = open_volume(volume, box, TRUE, &to);
	return FAILED(result) ? result : fill(&to, &from, palette, filter, key);
}

/* The graphics card copies between surfaces of its own when it can do the same as the filter. */
static BOOL copied_by_device(IDirect3DSurface9 *to, const RECT *to_rect, IDirect3DSurface9 *from, const RECT *from_rect, DWORD filter)
{
	D3DSURFACE_DESC target, source;
	IDirect3DDevice9 *device;
	const UINT way = filter & 0xff;
	if (filter & ~0xffu || way == D3DX_FILTER_NONE || way == D3DX_FILTER_TRIANGLE || FAILED(IDirect3DSurface9_GetDesc(to, &target)) ||
		FAILED(IDirect3DSurface9_GetDesc(from, &source)) || target.Pool != D3DPOOL_DEFAULT || source.Pool != D3DPOOL_DEFAULT ||
		!(target.Usage & D3DUSAGE_RENDERTARGET) || FAILED(IDirect3DSurface9_GetDevice(to, &device)))
		return FALSE;
	const HRESULT result = IDirect3DDevice9_StretchRect(device, from, from_rect, to, to_rect, way == D3DX_FILTER_POINT ? D3DTEXF_POINT : D3DTEXF_LINEAR);
	IDirect3DDevice9_Release(device);
	return SUCCEEDED(result);
}

HRESULT WINAPI D3DXLoadSurfaceFromSurface(IDirect3DSurface9 *surface, const PALETTEENTRY *palette, const RECT *rect, IDirect3DSurface9 *source,
	const PALETTEENTRY *own_palette, const RECT *own_rect, DWORD filter, D3DCOLOR key)
{
	opened from, to;
	if (!surface || !source)
		return D3DERR_INVALIDCALL;
	if (!key && copied_by_device(surface, rect, source, own_rect, filter))
		return D3D_OK;
	HRESULT result = open_surface(source, own_rect, FALSE, &from);
	if (FAILED(result))
		return result;
	from.view.palette = own_palette;
	result = open_surface(surface, rect, TRUE, &to);
	if (SUCCEEDED(result))
		result = fill(&to, &from.view, palette, filter, key);
	close_opened(&from);
	return result;
}

HRESULT WINAPI D3DXLoadVolumeFromVolume(IDirect3DVolume9 *volume, const PALETTEENTRY *palette, const D3DBOX *box, IDirect3DVolume9 *source,
	const PALETTEENTRY *own_palette, const D3DBOX *own_box, DWORD filter, D3DCOLOR key)
{
	opened from, to;
	if (!volume || !source)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_volume(source, own_box, FALSE, &from);
	if (FAILED(result))
		return result;
	from.view.palette = own_palette;
	result = open_volume(volume, box, TRUE, &to);
	if (SUCCEEDED(result))
		result = fill(&to, &from.view, palette, filter, key);
	close_opened(&from);
	return result;
}

HRESULT WINAPI D3DXLoadSurfaceFromFileInMemory(IDirect3DSurface9 *surface, const PALETTEENTRY *palette, const RECT *rect, const void *data,
	UINT size, const RECT *own_rect, DWORD filter, D3DCOLOR key, D3DXIMAGE_INFO *info)
{
	image_file file;
	picture from;
	opened to;
	if (!surface || !data || !size)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_image(data, size, TRUE, &file);
	if (FAILED(result))
		return result;
	image_level(&file, 0, 0, &from);
	if (own_rect && !within(own_rect, from.width, from.height))
		result = D3DERR_INVALIDCALL;
	else if (own_rect) {
		from.x = own_rect->left;
		from.y = own_rect->top;
		from.width = own_rect->right - own_rect->left;
		from.height = own_rect->bottom - own_rect->top;
	}
	from.depth = 1;
	if (SUCCEEDED(result))
		result = open_surface(surface, rect, TRUE, &to);
	if (SUCCEEDED(result))
		result = fill(&to, &from, palette, filter, key);
	if (SUCCEEDED(result) && info)
		*info = file.info;
	close_image(&file);
	return result;
}

HRESULT WINAPI D3DXLoadVolumeFromFileInMemory(IDirect3DVolume9 *volume, const PALETTEENTRY *palette, const D3DBOX *box, const void *data, UINT size,
	const D3DBOX *own_box, DWORD filter, D3DCOLOR key, D3DXIMAGE_INFO *info)
{
	image_file file;
	picture from;
	opened to;
	if (!volume || !data || !size)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_image(data, size, TRUE, &file);
	if (FAILED(result))
		return result;
	image_level(&file, 0, 0, &from);
	if (own_box && (own_box->Right > from.width || own_box->Bottom > from.height || own_box->Back > from.depth || own_box->Left > own_box->Right ||
		own_box->Top > own_box->Bottom || own_box->Front > own_box->Back))
		result = D3DERR_INVALIDCALL;
	else if (own_box) {
		from.x = own_box->Left;
		from.y = own_box->Top;
		from.z = own_box->Front;
		from.width = own_box->Right - own_box->Left;
		from.height = own_box->Bottom - own_box->Top;
		from.depth = own_box->Back - own_box->Front;
	}
	if (SUCCEEDED(result))
		result = open_volume(volume, box, TRUE, &to);
	if (SUCCEEDED(result))
		result = fill(&to, &from, palette, filter, key);
	if (SUCCEEDED(result) && info)
		*info = file.info;
	close_image(&file);
	return result;
}

/* What a device can make. */

static UINT power_above(UINT value)
{
	UINT power = 1;
	while (power < value && power < 1u << 31)
		power <<= 1;
	return power;
}

/* How unlike another format is: what it lacks counts more than what it has in excess. */
static UINT unlikeness(const pixel_format *wanted, const pixel_format *offered)
{
	static const BYTE video[4] = {0, 8, 8, 8}, clear[4] = {8, 8, 8, 8};
	const BYTE *const bits = wanted->kind == PIXEL_PAIR ? video : wanted->kind == PIXEL_BLOCK || wanted->kind == PIXEL_INDEXED ? clear : wanted->bits;
	UINT sum = offered->kind != wanted->kind ? 1 : 0;
	if (!wanted->is_signed != !offered->is_signed)
		sum += 200;
	for (int channel = 0; channel < 4; ++channel) {
		const BOOL gray = wanted->kind == PIXEL_GRAY && offered->kind != PIXEL_GRAY && channel > 1;
		const int want = gray ? bits[1] : bits[channel], have = offered->bits[channel];
		sum += have < want ? 32u * (want - have) + (have ? 0 : 500) : (UINT)(have - want);
	}
	return sum;
}
