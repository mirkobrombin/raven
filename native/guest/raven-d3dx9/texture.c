/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Surfaces, volumes and textures filled from memory, files and each other, and saved. */
#include "d3dx.h"

#define DEFAULT_WAY (D3DX_FILTER_TRIANGLE | D3DX_FILTER_DITHER)
/* The faces of a cube do not go round: beyond an edge comes the mirror of the face. */
#define CUBE_WAY (DEFAULT_WAY | D3DX_FILTER_MIRROR)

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
		if (desc->MultiSampleType != D3DMULTISAMPLE_NONE || !(desc->Usage & D3DUSAGE_RENDERTARGET)) {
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
		result = D3DERR_INVALIDCALL;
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
		/* A part of a render target is written over what is there; elsewhere only the part goes back. */
		result = copy_for(surface, &desc, !writes || desc.Usage & D3DUSAGE_RENDERTARGET, &out->copy);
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

/* A way to filter, mirrored sides, dithering and the curve of screens: any other bit makes the filter wrong. */
static BOOL known_filter(DWORD filter)
{
	const DWORD way = filter & 0xffff;
	return filter == D3DX_DEFAULT || (way >= D3DX_FILTER_NONE && way <= D3DX_FILTER_BOX && !(filter >> 23));
}

/* Copies into what was opened and closes it. */
static HRESULT fill(opened *to, const picture *from, const PALETTEENTRY *palette, DWORD filter, D3DCOLOR key)
{
	to->view.palette = palette;
	const HRESULT result = known_filter(filter) ? copy_picture(&to->view, from, way_of(filter), key) : D3DERR_INVALIDCALL, closed = close_opened(to);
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
	if (!surface || !source || !known_filter(filter))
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

/* The uses no texture has, asked of the library. */
enum { UNKNOWN_USES = 0xef6001ec };

static HRESULT requirements(IDirect3DDevice9 *device, D3DRESOURCETYPE type, UINT *width, UINT *height, UINT *depth, UINT *levels, DWORD usage,
	D3DFORMAT *format, D3DPOOL pool)
{
	D3DDEVICE_CREATION_PARAMETERS parameters;
	D3DDISPLAYMODE mode;
	D3DCAPS9 caps;
	IDirect3D9 *direct3d;
	if (!device || pool > D3DPOOL_SCRATCH)
		return D3DERR_INVALIDCALL;
	if (usage & UNKNOWN_USES)
		return D3DERR_INVALIDCALL;
	/* A device of the extended kind has no managed pool. */
	IDirect3DDevice9Ex *extended;
	if (pool == D3DPOOL_MANAGED && SUCCEEDED(IDirect3DDevice9_QueryInterface(device, &IID_IDirect3DDevice9Ex, (void **)&extended))) {
		IDirect3DDevice9Ex_Release(extended);
		return D3DERR_INVALIDCALL;
	}
	HRESULT result = IDirect3DDevice9_GetDeviceCaps(device, &caps);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_GetCreationParameters(device, &parameters);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_GetDisplayMode(device, 0, &mode);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_GetDirect3D(device, &direct3d);
	if (FAILED(result))
		return result;
	/* The first card is asked, whichever the device is on. One that is not known stands for the usual one. */
	const D3DFORMAT asked = format && *replacements_of(*format) ? *format : D3DFMT_A8R8G8B8;
	D3DFORMAT chosen = asked;
	if (pool != D3DPOOL_SCRATCH &&
		FAILED(IDirect3D9_CheckDeviceFormat(direct3d, D3DADAPTER_DEFAULT, parameters.DeviceType, mode.Format, usage, type, asked))) {
		const BYTE *offered = replacements_of(asked);
		while (*offered && FAILED(IDirect3D9_CheckDeviceFormat(direct3d, D3DADAPTER_DEFAULT, parameters.DeviceType, mode.Format, usage, type, *offered)))
			++offered;
		chosen = *offered;
	}
	IDirect3D9_Release(direct3d);
	if (chosen == D3DFMT_UNKNOWN)
		return D3DERR_NOTAVAILABLE;
	if (format)
		*format = chosen;
	/* The sizes: 256 when none is given, a power of two where the device wants one, whole blocks, and no more than the device's most. */
	UINT sizes[3] = {width ? *width : D3DX_DEFAULT, height ? *height : D3DX_DEFAULT, depth ? *depth : 1};
	const DWORD power_flag = type == D3DRTYPE_TEXTURE ? D3DPTEXTURECAPS_POW2 : type == D3DRTYPE_CUBETEXTURE ? D3DPTEXTURECAPS_CUBEMAP_POW2 :
		D3DPTEXTURECAPS_VOLUMEMAP_POW2;
	const BOOL conditional = (caps.TextureCaps & D3DPTEXTURECAPS_NONPOW2CONDITIONAL) != 0;
	const BOOL loose = type == D3DRTYPE_TEXTURE && conditional && levels && *levels == 1;
	const UINT most[3] = {type == D3DRTYPE_VOLUMETEXTURE ? caps.MaxVolumeExtent : caps.MaxTextureWidth,
		type == D3DRTYPE_VOLUMETEXTURE ? caps.MaxVolumeExtent : caps.MaxTextureHeight, caps.MaxVolumeExtent};
	const pixel_format *const own = format_of(chosen);
	const UINT unit = own && own->kind == PIXEL_BLOCK ? 4 : 1;
	if (sizes[0] == D3DX_DEFAULT && sizes[1] == D3DX_DEFAULT)
		sizes[0] = sizes[1] = 256;
	else if (sizes[0] == D3DX_DEFAULT)
		sizes[0] = sizes[1] ? sizes[1] : 1;
	else if (sizes[1] == D3DX_DEFAULT)
		sizes[1] = sizes[0] ? sizes[0] : 1;
	if (sizes[2] == D3DX_DEFAULT)
		sizes[2] = 1;
	for (int side = 0; side < 3; ++side) {
		if (caps.TextureCaps & power_flag && !loose)
			sizes[side] = power_above(MAX(sizes[side], 1));
		sizes[side] = MIN(MAX(sizes[side], 1), MAX(most[side], 1));
		if (side < 2)
			sizes[side] = (sizes[side] + unit - 1) / unit * unit;
		sizes[side] = MIN(sizes[side], MAX(most[side], 1));
	}
	if (type == D3DRTYPE_TEXTURE && caps.TextureCaps & D3DPTEXTURECAPS_SQUAREONLY)
		sizes[0] = sizes[1] = MIN(sizes[0], sizes[1]);
	if (width)
		*width = type == D3DRTYPE_CUBETEXTURE ? MIN(sizes[0], sizes[1]) : sizes[0];
	if (height)
		*height = sizes[1];
	if (depth)
		*depth = sizes[2];
	if (levels) {
		const BOOL odd = sizes[0] & (sizes[0] - 1) || sizes[1] & (sizes[1] - 1) || sizes[2] & (sizes[2] - 1);
		UINT all = 1;
		for (UINT longest = MAX(MAX(sizes[0], sizes[1]), sizes[2]); longest > 1; longest >>= 1)
			++all;
		const DWORD chain = type == D3DRTYPE_TEXTURE ? D3DPTEXTURECAPS_MIPMAP : type == D3DRTYPE_CUBETEXTURE ? D3DPTEXTURECAPS_MIPCUBEMAP :
			D3DPTEXTURECAPS_MIPVOLUMEMAP;
		if (usage & D3DUSAGE_AUTOGENMIPMAP) {
			if (*levels > 1)
				*levels = 0;
		} else if (!(caps.TextureCaps & chain) || (conditional && odd))
			*levels = 1;
		else if (!*levels || *levels > all)
			*levels = all;
	}
	return D3D_OK;
}

HRESULT WINAPI D3DXCheckTextureRequirements(IDirect3DDevice9 *device, UINT *width, UINT *height, UINT *levels, DWORD usage, D3DFORMAT *format,
	D3DPOOL pool)
{
	return requirements(device, D3DRTYPE_TEXTURE, width, height, NULL, levels, usage, format, pool);
}

HRESULT WINAPI D3DXCheckCubeTextureRequirements(IDirect3DDevice9 *device, UINT *size, UINT *levels, DWORD usage, D3DFORMAT *format, D3DPOOL pool)
{
	UINT height = size ? *size : D3DX_DEFAULT;
	return requirements(device, D3DRTYPE_CUBETEXTURE, size, &height, NULL, levels, usage, format, pool);
}

HRESULT WINAPI D3DXCheckVolumeTextureRequirements(IDirect3DDevice9 *device, UINT *width, UINT *height, UINT *depth, UINT *levels, DWORD usage,
	D3DFORMAT *format, D3DPOOL pool)
{
	return requirements(device, D3DRTYPE_VOLUMETEXTURE, width, height, depth, levels, usage, format, pool);
}

static HRESULT make_texture(IDirect3DDevice9 *device, D3DRESOURCETYPE type, UINT width, UINT height, UINT depth, UINT levels, DWORD usage,
	D3DFORMAT format, D3DPOOL pool, void *out)
{
	if (type == D3DRTYPE_TEXTURE)
		return IDirect3DDevice9_CreateTexture(device, width, height, levels, usage, format, pool, out, NULL);
	if (type == D3DRTYPE_CUBETEXTURE)
		return IDirect3DDevice9_CreateCubeTexture(device, width, levels, usage, format, pool, out, NULL);
	return IDirect3DDevice9_CreateVolumeTexture(device, width, height, depth, levels, usage, format, pool, out, NULL);
}

HRESULT WINAPI D3DXCreateTexture(IDirect3DDevice9 *device, UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool,
	IDirect3DTexture9 **out)
{
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	const HRESULT result = requirements(device, D3DRTYPE_TEXTURE, &width, &height, NULL, &levels, usage, &format, pool);
	return FAILED(result) ? result : make_texture(device, D3DRTYPE_TEXTURE, width, height, 1, levels, usage, format, pool, out);
}

HRESULT WINAPI D3DXCreateCubeTexture(IDirect3DDevice9 *device, UINT size, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool,
	IDirect3DCubeTexture9 **out)
{
	UINT height = size;
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	const HRESULT result = requirements(device, D3DRTYPE_CUBETEXTURE, &size, &height, NULL, &levels, usage, &format, pool);
	return FAILED(result) ? result : make_texture(device, D3DRTYPE_CUBETEXTURE, size, size, 1, levels, usage, format, pool, out);
}

HRESULT WINAPI D3DXCreateVolumeTexture(IDirect3DDevice9 *device, UINT width, UINT height, UINT depth, UINT levels, DWORD usage, D3DFORMAT format,
	D3DPOOL pool, IDirect3DVolumeTexture9 **out)
{
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	const HRESULT result = requirements(device, D3DRTYPE_VOLUMETEXTURE, &width, &height, &depth, &levels, usage, &format, pool);
	return FAILED(result) ? result : make_texture(device, D3DRTYPE_VOLUMETEXTURE, width, height, depth, levels, usage, format, pool, out);
}

/* Each level made smaller from the one before it. */

static UINT face_count(IDirect3DBaseTexture9 *texture)
{
	return IDirect3DBaseTexture9_GetType(texture) == D3DRTYPE_CUBETEXTURE ? 6 : 1;
}

static HRESULT filter_on_device(IDirect3DBaseTexture9 *texture, UINT face, UINT level, DWORD filter)
{
	IDirect3DSurface9 *surfaces[2] = {NULL};
	for (UINT index = 0; index < 2; ++index) {
		if (IDirect3DBaseTexture9_GetType(texture) == D3DRTYPE_TEXTURE)
			IDirect3DTexture9_GetSurfaceLevel((IDirect3DTexture9 *)texture, level + index, &surfaces[index]);
		else if (IDirect3DBaseTexture9_GetType(texture) == D3DRTYPE_CUBETEXTURE)
			IDirect3DCubeTexture9_GetCubeMapSurface((IDirect3DCubeTexture9 *)texture, (D3DCUBEMAP_FACES)face, level + index, &surfaces[index]);
	}
	const HRESULT result = surfaces[0] && surfaces[1] ? D3DXLoadSurfaceFromSurface(surfaces[1], NULL, NULL, surfaces[0], NULL, NULL, filter, 0) :
		D3DERR_INVALIDCALL;
	for (UINT index = 0; index < 2; ++index)
		if (surfaces[index])
			IDirect3DSurface9_Release(surfaces[index]);
	return result;
}

HRESULT WINAPI D3DXFilterTexture(IDirect3DBaseTexture9 *texture, const PALETTEENTRY *palette, UINT level, DWORD filter)
{
	if (!texture)
		return D3DERR_INVALIDCALL;
	if (level == D3DX_DEFAULT)
		level = 0;
	const UINT levels = IDirect3DBaseTexture9_GetLevelCount(texture), faces = face_count(texture);
	if (level >= levels)
		return D3DERR_INVALIDCALL;
	for (UINT face = 0; face < faces; ++face) {
		DWORD way = filter;
		for (UINT next = level + 1; next < levels; ++next) {
			opened source, target;
			/* Boxes halve the level before; every other filter goes back to the first one. */
			const UINT from = next == level + 1 || (way & 0xff) == D3DX_FILTER_BOX ? next - 1 : level;
			HRESULT result = open_level(texture, face, from, FALSE, &source);
			if (FAILED(result)) {
				result = filter_on_device(texture, face, next - 1, filter == D3DX_DEFAULT ? D3DX_FILTER_LINEAR : filter);
				if (FAILED(result))
					return result;
				continue;
			}
			const picture *const view = &source.view;
			if (way == D3DX_DEFAULT) {
				const BOOL halves = !(view->width & (view->width - 1)) && !(view->height & (view->height - 1)) && !(view->depth & (view->depth - 1));
				way = halves ? D3DX_FILTER_BOX : faces > 1 ? CUBE_WAY : DEFAULT_WAY;
			}
			source.view.palette = palette;
			result = open_level(texture, face, next, TRUE, &target);
			if (SUCCEEDED(result))
				result = fill(&target, view, palette, way, 0);
			close_opened(&source);
			if (FAILED(result))
				return result;
		}
	}
	return D3D_OK;
}

/* Textures from files. */

static D3DFORMAT with_alpha(D3DFORMAT format)
{
	switch (format) {
	case D3DFMT_X8R8G8B8:
	case D3DFMT_R8G8B8:
		return D3DFMT_A8R8G8B8;
	case D3DFMT_X8B8G8R8:
		return D3DFMT_A8B8G8R8;
	case D3DFMT_X1R5G5B5:
	case D3DFMT_R5G6B5:
		return D3DFMT_A1R5G5B5;
	case D3DFMT_X4R4G4B4:
		return D3DFMT_A4R4G4B4;
	case D3DFMT_R3G3B2:
		return D3DFMT_A8R3G3B2;
	case D3DFMT_L8:
		return D3DFMT_A8L8;
	case D3DFMT_L16:
		return D3DFMT_A16B16G16R16;
	default:
		return format;
	}
}

static UINT size_from(UINT asked, UINT own)
{
	if (!asked || asked == D3DX_DEFAULT)
		return power_above(own);
	return asked == D3DX_DEFAULT_NONPOW2 || asked == D3DX_FROM_FILE ? own : asked;
}

static HRESULT texture_from(IDirect3DDevice9 *device, D3DRESOURCETYPE type, const void *data, UINT size, UINT width, UINT height, UINT depth,
	UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, DWORD filter, DWORD mip_filter, D3DCOLOR key, D3DXIMAGE_INFO *info,
	PALETTEENTRY *palette, void *out)
{
	image_file file;
	IDirect3DBaseTexture9 *texture = NULL, *staging = NULL;
	if (!device || !out || !data || !size)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_image(data, size, TRUE, &file);
	if (FAILED(result))
		return result;
	if (type == D3DRTYPE_CUBETEXTURE && file.info.ResourceType != D3DRTYPE_CUBETEXTURE) {
		close_image(&file);
		return E_FAIL;
	}
	/* Levels of the file the program leaves out, named beside the filter for the levels. */
	UINT skipped = 0;
	if (file.info.ImageFileFormat == D3DXIFF_DDS && mip_filter != D3DX_DEFAULT)
		skipped = MIN(mip_filter >> D3DX_SKIP_DDS_MIP_LEVELS_SHIFT & D3DX_SKIP_DDS_MIP_LEVELS_MASK, file.info.MipLevels - 1);
	const UINT held = file.info.MipLevels - skipped;
	D3DXIMAGE_INFO told = file.info;
	told.MipLevels = held;
	told.Width = MAX(told.Width >> skipped, 1);
	told.Height = MAX(told.Height >> skipped, 1);
	told.Depth = MAX(told.Depth >> skipped, 1);
	/* The file is described even when no texture comes of it. */
	if (info)
		*info = told;
	/* The sides of a cube are as long as the longest side of its faces. */
	const UINT longest = MAX(told.Width, told.Height);
	const BOOL exact = width == D3DX_FROM_FILE || height == D3DX_FROM_FILE;
	width = size_from(width, type == D3DRTYPE_CUBETEXTURE ? longest : told.Width);
	height = size_from(height, type == D3DRTYPE_CUBETEXTURE ? longest : told.Height);
	depth = size_from(depth, told.Depth);
	const UINT own_width = width, own_height = height;
	if (levels == D3DX_DEFAULT)
		levels = 0;
	else if (levels == D3DX_FROM_FILE)
		levels = held;
	if (format == D3DFMT_UNKNOWN || format == D3DFMT_FROM_FILE || format == (D3DFORMAT)D3DX_DEFAULT)
		format = key ? with_alpha(file.info.Format) : file.info.Format;
	result = requirements(device, type, &width, &height, &depth, &levels, usage, &format, pool);
	/* The size of the file is taken as it is, or not at all. */
	if (SUCCEEDED(result) && exact && (width != own_width || height != own_height))
		result = D3DERR_NOTAVAILABLE;
	if (SUCCEEDED(result))
		result = make_texture(device, type, width, height, depth, levels, usage, format, pool, &texture);
	/* What only the graphics card can reach is filled through a texture in system memory. */
	if (SUCCEEDED(result) && pool == D3DPOOL_DEFAULT && !(usage & D3DUSAGE_DYNAMIC))
		result = make_texture(device, type, width, height, depth, usage & D3DUSAGE_AUTOGENMIPMAP ? 1 : levels, 0, format, D3DPOOL_SYSTEMMEM, &staging);
	IDirect3DBaseTexture9 *const target = staging ? staging : texture;
	/* The levels the file lacks are made of the ones before them by points or boxes alone. Whatever else is asked, even a filter that is wrong
	 * elsewhere, they are made of the file's last level. */
	const DWORD way = mip_filter & 0xff;
	const BOOL shrinks = mip_filter == D3DX_DEFAULT || way == D3DX_FILTER_POINT || way == D3DX_FILTER_BOX;
	const UINT made = SUCCEEDED(result) ? IDirect3DBaseTexture9_GetLevelCount(target) : 0, filled = shrinks ? MIN(made, held) : made;
	const PALETTEENTRY *const colors = file.indexed ? file.palette : NULL;
	for (UINT face = 0; SUCCEEDED(result) && face < (type == D3DRTYPE_CUBETEXTURE ? 6u : 1u); ++face)
		for (UINT level = 0; SUCCEEDED(result) && level < filled; ++level) {
			picture from;
			opened to;
			image_level(&file, face, MIN(level, held - 1) + skipped, &from);
			if (type != D3DRTYPE_VOLUMETEXTURE)
				from.depth = 1;
			result = open_level(target, face, level, TRUE, &to);
			if (SUCCEEDED(result))
				result = fill(&to, &from, colors, type == D3DRTYPE_CUBETEXTURE && filter == D3DX_DEFAULT ? CUBE_WAY : filter, key);
		}
	if (SUCCEEDED(result) && filled < made)
		result = D3DXFilterTexture(target, colors, filled - 1, mip_filter == D3DX_DEFAULT ? mip_filter : mip_filter & 0x7f00ff);
	if (SUCCEEDED(result) && staging)
		result = IDirect3DDevice9_UpdateTexture(device, staging, texture);
	if (staging)
		IDirect3DBaseTexture9_Release(staging);
	if (SUCCEEDED(result)) {
		if (palette && file.indexed)
			memcpy(palette, file.palette, sizeof file.palette);
		else if (palette)
			memset(palette, 0xff, sizeof file.palette);
		*(IDirect3DBaseTexture9 **)out = texture;
	} else if (texture)
		IDirect3DBaseTexture9_Release(texture);
	close_image(&file);
	return result;
}

HRESULT WINAPI D3DXCreateTextureFromFileInMemoryEx(IDirect3DDevice9 *device, const void *data, UINT size, UINT width, UINT height, UINT levels,
	DWORD usage, D3DFORMAT format, D3DPOOL pool, DWORD filter, DWORD mip_filter, D3DCOLOR key, D3DXIMAGE_INFO *info, PALETTEENTRY *palette,
	IDirect3DTexture9 **out)
{
	return texture_from(device, D3DRTYPE_TEXTURE, data, size, width, height, 1, levels, usage, format, pool, filter, mip_filter, key, info, palette, out);
}

HRESULT WINAPI D3DXCreateCubeTextureFromFileInMemoryEx(IDirect3DDevice9 *device, const void *data, UINT size, UINT edge, UINT levels, DWORD usage,
	D3DFORMAT format, D3DPOOL pool, DWORD filter, DWORD mip_filter, D3DCOLOR key, D3DXIMAGE_INFO *info, PALETTEENTRY *palette,
	IDirect3DCubeTexture9 **out)
{
	return texture_from(device, D3DRTYPE_CUBETEXTURE, data, size, edge, edge, 1, levels, usage, format, pool, filter, mip_filter, key, info, palette, out);
}

HRESULT WINAPI D3DXCreateVolumeTextureFromFileInMemoryEx(IDirect3DDevice9 *device, const void *data, UINT size, UINT width, UINT height, UINT depth,
	UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, DWORD filter, DWORD mip_filter, D3DCOLOR key, D3DXIMAGE_INFO *info,
	PALETTEENTRY *palette, IDirect3DVolumeTexture9 **out)
{
	return texture_from(device, D3DRTYPE_VOLUMETEXTURE, data, size, width, height, depth, levels, usage, format, pool, filter, mip_filter, key, info,
		palette, out);
}

HRESULT WINAPI D3DXCreateTextureFromFileInMemory(IDirect3DDevice9 *device, const void *data, UINT size, IDirect3DTexture9 **out)
{
	return D3DXCreateTextureFromFileInMemoryEx(device, data, size, D3DX_DEFAULT, D3DX_DEFAULT, D3DX_DEFAULT, 0, D3DFMT_UNKNOWN, D3DPOOL_MANAGED,
		D3DX_DEFAULT, D3DX_DEFAULT, 0, NULL, NULL, out);
}

HRESULT WINAPI D3DXCreateCubeTextureFromFileInMemory(IDirect3DDevice9 *device, const void *data, UINT size, IDirect3DCubeTexture9 **out)
{
	return D3DXCreateCubeTextureFromFileInMemoryEx(device, data, size, D3DX_DEFAULT, D3DX_DEFAULT, 0, D3DFMT_UNKNOWN, D3DPOOL_MANAGED,
		D3DX_DEFAULT, D3DX_DEFAULT, 0, NULL, NULL, out);
}

HRESULT WINAPI D3DXCreateVolumeTextureFromFileInMemory(IDirect3DDevice9 *device, const void *data, UINT size, IDirect3DVolumeTexture9 **out)
{
	return D3DXCreateVolumeTextureFromFileInMemoryEx(device, data, size, D3DX_DEFAULT, D3DX_DEFAULT, D3DX_DEFAULT, D3DX_DEFAULT, 0, D3DFMT_UNKNOWN,
		D3DPOOL_MANAGED, D3DX_DEFAULT, D3DX_DEFAULT, 0, NULL, NULL, out);
}

/* The four other places an image comes from, each with what the function takes before and after the place: a file and a resource, by names of
 * both kinds. */
#define LIST(...) __VA_ARGS__
#define FROM_PLACES(name, ex, before, before_names, after, after_names) \
	HRESULT WINAPI name##FromFile##ex##W(before const WCHAR *path after) \
	{ \
		void *data; \
		DWORD size; \
		if (!path) \
			return D3DERR_INVALIDCALL; \
		if (FAILED(read_file(path, &data, &size))) \
			return D3DXERR_INVALIDDATA; \
		const HRESULT result = name##FromFileInMemory##ex(before_names data, size after_names); \
		FREE(data); \
		return result; \
	} \
	HRESULT WINAPI name##FromFile##ex##A(before const char *path after) \
	{ \
		WCHAR *const wide = path ? wide_text(path) : NULL; \
		const HRESULT result = name##FromFile##ex##W(before_names wide after_names); \
		FREE(wide); \
		return result; \
	} \
	HRESULT WINAPI name##FromResource##ex##W(before HMODULE module, const WCHAR *resource after) \
	{ \
		const void *data; \
		DWORD size; \
		const HRESULT found = find_resource(module, resource, TRUE, NULL, &data, &size); \
		return FAILED(found) ? found : name##FromFileInMemory##ex(before_names data, size after_names); \
	} \
	HRESULT WINAPI name##FromResource##ex##A(before HMODULE module, const char *resource after) \
	{ \
		const void *data; \
		DWORD size; \
		const HRESULT found = find_resource(module, resource, FALSE, NULL, &data, &size); \
		return FAILED(found) ? found : name##FromFileInMemory##ex(before_names data, size after_names); \
	}

#define REST LIST(, DWORD usage, D3DFORMAT format, D3DPOOL pool, DWORD filter, DWORD mip_filter, D3DCOLOR key, D3DXIMAGE_INFO *info, PALETTEENTRY *palette)
#define REST_NAMES LIST(, usage, format, pool, filter, mip_filter, key, info, palette, out)
FROM_PLACES(D3DXGetImageInfo, , , , LIST(, D3DXIMAGE_INFO *info), LIST(, info))
FROM_PLACES(D3DXCreateTexture, , LIST(IDirect3DDevice9 *device,), LIST(device,), LIST(, IDirect3DTexture9 **out), LIST(, out))
FROM_PLACES(D3DXCreateCubeTexture, , LIST(IDirect3DDevice9 *device,), LIST(device,), LIST(, IDirect3DCubeTexture9 **out), LIST(, out))
FROM_PLACES(D3DXCreateVolumeTexture, , LIST(IDirect3DDevice9 *device,), LIST(device,), LIST(, IDirect3DVolumeTexture9 **out), LIST(, out))
FROM_PLACES(D3DXCreateTexture, Ex, LIST(IDirect3DDevice9 *device,), LIST(device,),
	LIST(, UINT width, UINT height, UINT levels REST, IDirect3DTexture9 **out), LIST(, width, height, levels REST_NAMES))
FROM_PLACES(D3DXCreateCubeTexture, Ex, LIST(IDirect3DDevice9 *device,), LIST(device,), LIST(, UINT edge, UINT levels REST, IDirect3DCubeTexture9 **out),
	LIST(, edge, levels REST_NAMES))
FROM_PLACES(D3DXCreateVolumeTexture, Ex, LIST(IDirect3DDevice9 *device,), LIST(device,),
	LIST(, UINT width, UINT height, UINT depth, UINT levels REST, IDirect3DVolumeTexture9 **out), LIST(, width, height, depth, levels REST_NAMES))
FROM_PLACES(D3DXLoadSurface, , LIST(IDirect3DSurface9 *surface, const PALETTEENTRY *palette, const RECT *rect,), LIST(surface, palette, rect,),
	LIST(, const RECT *own_rect, DWORD filter, D3DCOLOR key, D3DXIMAGE_INFO *info), LIST(, own_rect, filter, key, info))
FROM_PLACES(D3DXLoadVolume, , LIST(IDirect3DVolume9 *volume, const PALETTEENTRY *palette, const D3DBOX *box,), LIST(volume, palette, box,),
	LIST(, const D3DBOX *own_box, DWORD filter, D3DCOLOR key, D3DXIMAGE_INFO *info), LIST(, own_box, filter, key, info))

/* Saving. */

HRESULT WINAPI D3DXSaveSurfaceToFileInMemory(ID3DXBuffer **buffer, D3DXIMAGE_FILEFORMAT kind, IDirect3DSurface9 *surface,
	const PALETTEENTRY *palette, const RECT *rect)
{
	opened from;
	if (!buffer || !surface)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_surface(surface, rect, FALSE, &from);
	if (FAILED(result))
		return result;
	from.view.palette = palette;
	result = from.view.width && from.view.height ? save_pictures(buffer, kind, &from.view, 1, D3DRTYPE_TEXTURE) : D3DERR_INVALIDCALL;
	close_opened(&from);
	return result;
}

HRESULT WINAPI D3DXSaveVolumeToFileInMemory(ID3DXBuffer **buffer, D3DXIMAGE_FILEFORMAT kind, IDirect3DVolume9 *volume, const PALETTEENTRY *palette,
	const D3DBOX *box)
{
	opened from;
	if (!buffer || !volume)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_volume(volume, box, FALSE, &from);
	if (FAILED(result))
		return result;
	from.view.palette = palette;
	result = save_pictures(buffer, kind, &from.view, 1, D3DRTYPE_VOLUMETEXTURE);
	close_opened(&from);
	return result;
}

HRESULT WINAPI D3DXSaveTextureToFileInMemory(ID3DXBuffer **buffer, D3DXIMAGE_FILEFORMAT kind, IDirect3DBaseTexture9 *texture,
	const PALETTEENTRY *palette)
{
	if (!buffer || !texture)
		return D3DERR_INVALIDCALL;
	/* Only DDS holds more than the first image. */
	const D3DRESOURCETYPE type = IDirect3DBaseTexture9_GetType(texture);
	const UINT levels = kind == D3DXIFF_DDS ? IDirect3DBaseTexture9_GetLevelCount(texture) : 1, count = levels * (kind == D3DXIFF_DDS ? face_count(texture) : 1);
	opened *const all = ALLOC(count * sizeof *all);
	picture *const views = ALLOC(count * sizeof *views);
	HRESULT result = all && views ? D3D_OK : E_OUTOFMEMORY;
	UINT ready = 0;
	for (; SUCCEEDED(result) && ready < count; ++ready) {
		result = open_level(texture, ready / levels, ready % levels, FALSE, &all[ready]);
		if (FAILED(result))
			break;
		views[ready] = all[ready].view;
		views[ready].palette = palette;
	}
	if (SUCCEEDED(result))
		result = save_pictures(buffer, kind, views, levels, kind == D3DXIFF_DDS ? type : D3DRTYPE_TEXTURE);
	while (ready)
		close_opened(&all[--ready]);
	FREE(all);
	FREE(views);
	return result;
}

#define TO_FILES(name, parameters, names) \
	HRESULT WINAPI name##ToFileW(const WCHAR *path, D3DXIMAGE_FILEFORMAT kind, parameters) \
	{ \
		ID3DXBuffer *buffer; \
		if (!path) \
			return D3DERR_INVALIDCALL; \
		HRESULT result = name##ToFileInMemory(&buffer, kind, names); \
		if (FAILED(result)) \
			return result; \
		result = write_file(path, buffer); \
		ID3DXBuffer_Release(buffer); \
		return result; \
	} \
	HRESULT WINAPI name##ToFileA(const char *path, D3DXIMAGE_FILEFORMAT kind, parameters) \
	{ \
		WCHAR *const wide = path ? wide_text(path) : NULL; \
		const HRESULT result = name##ToFileW(wide, kind, names); \
		FREE(wide); \
		return result; \
	}
TO_FILES(D3DXSaveSurface, LIST(IDirect3DSurface9 *surface, const PALETTEENTRY *palette, const RECT *rect), LIST(surface, palette, rect))
TO_FILES(D3DXSaveVolume, LIST(IDirect3DVolume9 *volume, const PALETTEENTRY *palette, const D3DBOX *box), LIST(volume, palette, box))
TO_FILES(D3DXSaveTexture, LIST(IDirect3DBaseTexture9 *texture, const PALETTEENTRY *palette), LIST(texture, palette))

/* Textures filled by the program's function, texel by texel. */

typedef struct {
	LPD3DXFILL2D flat;
	LPD3DXFILL3D deep;
	void *data;
} filler;

static HRESULT fill_texture(IDirect3DBaseTexture9 *texture, const filler *with)
{
	const UINT levels = IDirect3DBaseTexture9_GetLevelCount(texture), faces = face_count(texture);
	const BOOL cube = faces == 6;
	for (UINT face = 0; face < faces; ++face)
		for (UINT level = 0; level < levels; ++level) {
			opened to;
			HRESULT result = open_level(texture, face, level, TRUE, &to);
			if (FAILED(result))
				return result;
			picture from = {format_of(D3DFMT_A32B32G32R32F)};
			from.width = from.whole_width = to.view.width;
			from.height = from.whole_height = to.view.height;
			from.depth = to.view.depth;
			from.row_pitch = from.width * sizeof(D3DXVECTOR4);
			from.slice_pitch = from.row_pitch * from.height;
			D3DXVECTOR4 *const values = ALLOC((size_t)from.slice_pitch * from.depth);
			from.bits = (BYTE *)values;
			if (!values) {
				close_opened(&to);
				return E_OUTOFMEMORY;
			}
			D3DXVECTOR3 texel = {(cube ? 2.0f : 1.0f) / from.width, (cube ? 2.0f : 1.0f) / from.height, (cube ? 2.0f : 1.0f) / (cube ? from.width : from.depth)};
			/* A face is flat along the axis it looks to. */
			if (cube)
				((float *)&texel)[face / 2] = 0;
			for (UINT z = 0; z < from.depth; ++z)
				for (UINT y = 0; y < from.height; ++y)
					for (UINT x = 0; x < from.width; ++x) {
						D3DXVECTOR3 place = {(x + 0.5f) / from.width, (y + 0.5f) / from.height, (z + 0.5f) / from.depth};
						D3DXVECTOR4 *const value = values + ((size_t)z * from.height + y) * from.width + x;
						if (cube)
							face_direction(face, place.x * 2 - 1, place.y * 2 - 1, &place);
						if (with->flat)
							with->flat(value, (const D3DXVECTOR2 *)&place, (const D3DXVECTOR2 *)&texel, with->data);
						else
							with->deep(value, &place, &texel, with->data);
					}
			result = fill(&to, &from, NULL, D3DX_FILTER_NONE | D3DX_FILTER_DITHER, 0);
			FREE(values);
			if (FAILED(result))
				return result;
		}
	return D3D_OK;
}

HRESULT WINAPI D3DXFillTexture(IDirect3DTexture9 *texture, LPD3DXFILL2D function, void *data)
{
	const filler with = {function, NULL, data};
	return texture && function ? fill_texture((IDirect3DBaseTexture9 *)texture, &with) : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXFillCubeTexture(IDirect3DCubeTexture9 *texture, LPD3DXFILL3D function, void *data)
{
	const filler with = {NULL, function, data};
	return texture && function ? fill_texture((IDirect3DBaseTexture9 *)texture, &with) : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXFillVolumeTexture(IDirect3DVolumeTexture9 *texture, LPD3DXFILL3D function, void *data)
{
	const filler with = {NULL, function, data};
	return texture && function ? fill_texture((IDirect3DBaseTexture9 *)texture, &with) : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXComputeNormalMap(IDirect3DTexture9 *texture, IDirect3DTexture9 *source, const PALETTEENTRY *palette, DWORD flags, DWORD channel,
	FLOAT amplitude)
{
	opened from, to;
	picture made;
	if (!texture || !source)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_level((IDirect3DBaseTexture9 *)source, 0, 0, FALSE, &from);
	if (FAILED(result))
		return result;
	from.view.palette = palette;
	result = open_level((IDirect3DBaseTexture9 *)texture, 0, 0, TRUE, &to);
	if (SUCCEEDED(result)) {
		result = make_normals(&from.view, flags, channel, amplitude, to.view.format, &made);
		if (SUCCEEDED(result))
			result = fill(&to, &made, NULL, D3DX_DEFAULT, 0);
		else
			close_opened(&to);
		if (SUCCEEDED(result))
			result = D3DXFilterTexture((IDirect3DBaseTexture9 *)texture, NULL, 0, D3DX_DEFAULT);
		FREE(made.bits);
	}
	close_opened(&from);
	return result;
}

HRESULT WINAPI D3DXSHProjectCubeMap(UINT order, IDirect3DCubeTexture9 *texture, FLOAT *red, FLOAT *green, FLOAT *blue)
{
	opened faces[6];
	picture views[6];
	UINT ready = 0;
	HRESULT result = D3D_OK;
	if (!texture || !red || order < SH_LOWEST || order > SH_HIGHEST)
		return D3DERR_INVALIDCALL;
	for (; ready < 6 && SUCCEEDED(result = open_level((IDirect3DBaseTexture9 *)texture, ready, 0, FALSE, &faces[ready])); ++ready)
		views[ready] = faces[ready].view;
	if (SUCCEEDED(result))
		result = project_cube(order, views, red, green, blue);
	while (ready)
		close_opened(&faces[--ready]);
	return result;
}
