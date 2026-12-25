/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The interfaces of a surface as a texture, by which the versions before the seventh load it and give it a number. */
#include "direct3d.h"

static HRESULT WINAPI texture_query_face(void *self, REFIID iid, void **out) { return IDirectDrawSurface7_QueryInterface((IDirectDrawSurface7 *)&surface_of(self)->faces[FACE_7], iid, out); }
static ULONG WINAPI texture_reference(void *self)
{
	ENTER;
	const LONG held = ++((face *)self)->held;
	if (held == 1)
		keep_surface(surface_of(self));
	LEAVE;
	return held;
}
static ULONG WINAPI texture_release(void *self)
{
	ENTER;
	const LONG left = release_face(self);
	LEAVE;
	return left;
}
static HRESULT WINAPI texture_initialize(void *self, IDirect3DDevice *on, IDirectDrawSurface *from) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI texture_name(void *self, void *on, D3DTEXTUREHANDLE *out)
{
	if (!on || !out)
		return DDERR_INVALIDPARAMS;
	ENTER;
	*out = name_object(NAMED_TEXTURE, surface_of(self));
	ANSWER(D3D_OK);
}
/* The change of a palette is seen by itself. */
static HRESULT WINAPI texture_colors(void *self, DWORD first, DWORD count) { return D3D_OK; }
static HRESULT WINAPI texture_load(void *self, void *from)
{
	if (!from)
		return DDERR_INVALIDPARAMS;
	ENTER;
	ANSWER(load_texture(surface_of(self), surface_of(from)));
}
static HRESULT WINAPI texture_unload(void *self) { return DDERR_UNSUPPORTED; }

#define ANY (void *)
static const IDirect3DTextureVtbl first_table = {ANY texture_query_face, ANY texture_reference, ANY texture_release, ANY texture_initialize, ANY texture_name, ANY texture_colors, ANY texture_load, ANY texture_unload};
static const IDirect3DTexture2Vtbl second_table = {ANY texture_query_face, ANY texture_reference, ANY texture_release, ANY texture_name, ANY texture_colors, ANY texture_load};

HRESULT texture_query(surface *from, REFIID iid, void **out)
{
	const int version = IsEqualIID(iid, &IID_IDirect3DTexture) ? 0 : IsEqualIID(iid, &IID_IDirect3DTexture2) ? 1 : -1;
	if (version < 0)
		return E_NOINTERFACE;
	face *const found = &from->textures[version];
	if (!found->table)
		*found = (face){version ? (const void *)&second_table : &first_table, from, 0, version};
	texture_reference(found);
	*out = found;
	return S_OK;
}

/* ---- loading ---- */

/* Gives one level the pixels of another; compressed ones go by whole blocks. */
static HRESULT load_level(surface *to, const POINT *place, surface *from, const RECT *part)
{
	const DDPIXELFORMAT *const format = &to->about.ddpfPixelFormat;
	const int width = to->about.dwWidth, height = to->about.dwHeight;
	RECT taken = *part, given;
	if (!same_format(format, &from->about.ddpfPixelFormat))
		return DDERR_INVALIDPIXELFORMAT;
	taken.right = min(min(taken.right, (LONG)from->about.dwWidth), taken.left + width - place->x);
	taken.bottom = min(min(taken.bottom, (LONG)from->about.dwHeight), taken.top + height - place->y);
	if (IsRectEmpty(&taken) || place->x < 0 || place->y < 0 || taken.left < 0 || taken.top < 0)
		return D3D_OK;
	fetch(to);
	fetch(from);
	if (format->dwFlags & DDPF_FOURCC && block_bytes(format)) {
		const int block = block_bytes(format), row = ((taken.right - taken.left + 3) / 4) * block;
		for (LONG y = 0; y < taken.bottom - taken.top; y += 4)
			memcpy(to->store.bits + (place->y + y) / 4 * to->store.pitch + place->x / 4 * block, from->store.bits + (taken.top + y) / 4 * from->store.pitch + taken.left / 4 * block, row);
	} else {
		const picture target = {to->store.bits, to->store.pitch, width, height, format}, source = {from->store.bits, from->store.pitch, from->about.dwWidth, from->about.dwHeight, &from->about.ddpfPixelFormat};
		const copy_rule rule = {0};
		SetRect(&given, place->x, place->y, place->x + taken.right - taken.left, place->y + taken.bottom - taken.top);
		copy_pixels(&target, &given, &source, &taken, &given, &rule);
	}
	++to->store.written;
	++to->changes;
	return D3D_OK;
}

static surface *side_of(surface *top, DWORD side)
{
	if (top->about.ddsCaps.dwCaps2 & side || !(top->about.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP))
		return top;
	for (const attachment *at = top->attached; at; at = at->next)
		if (at->what->about.ddsCaps.dwCaps2 & side)
			return at->what;
	return NULL;
}

/* All the levels both have, each a half of the one before. */
static HRESULT load_levels(surface *to, const POINT *place, surface *from, const RECT *part)
{
	RECT taken = *part;
	POINT put = *place;
	/* A smaller texture is loaded from the level that has its size. */
	while (from && from->about.dwWidth > to->about.dwWidth && from->about.dwHeight > to->about.dwHeight && next_level(from)) {
		from = next_level(from);
		SetRect(&taken, taken.left / 2, taken.top / 2, max(1, taken.right / 2), max(1, taken.bottom / 2));
	}
	for (; to && from; to = next_level(to), from = next_level(from)) {
		const HRESULT status = load_level(to, &put, from, &taken);
		if (FAILED(status))
			return status;
		SetRect(&taken, taken.left / 2, taken.top / 2, max(taken.left / 2 + 1, taken.right / 2), max(taken.top / 2 + 1, taken.bottom / 2));
		put = (POINT){put.x / 2, put.y / 2};
	}
	return D3D_OK;
}

static void load_colors(surface *to, const surface *from)
{
	if (to->colors && from->colors && to->colors != from->colors)
		IDirectDrawPalette_SetEntries(&to->colors->face, 0, 0, min(to->colors->count, from->colors->count), (PALETTEENTRY *)from->colors->entries);
	if (from->about.dwFlags & DDSD_CKSRCBLT) {
		to->about.dwFlags |= DDSD_CKSRCBLT;
		to->about.ddckCKSrcBlt = from->about.ddckCKSrcBlt;
	}
}

HRESULT load_texture(surface *to, surface *from)
{
	const POINT start = {0, 0};
	const RECT all = {0, 0, from->about.dwWidth, from->about.dwHeight};
	if (to == from)
		return D3D_OK;
	if (to->about.dwWidth != from->about.dwWidth || to->about.dwHeight != from->about.dwHeight || to->locked_count || from->locked_count)
		return D3DERR_TEXTURE_LOAD_FAILED;
	/* A texture made to be loaded has its memory from now on. */
	to->about.ddsCaps.dwCaps &= ~DDSCAPS_ALLOCONLOAD;
	load_colors(to, from);
	return FAILED(load_levels(to, &start, from, &all)) ? D3DERR_TEXTURE_LOAD_FAILED : D3D_OK;
}

HRESULT load_part(surface *to, const POINT *place, surface *from, const RECT *part)
{
	const POINT start = place ? *place : (POINT){0, 0};
	RECT taken;
	SetRect(&taken, 0, 0, from->about.dwWidth, from->about.dwHeight);
	if (part)
		taken = *part;
	if (!(to->about.ddsCaps.dwCaps & DDSCAPS_TEXTURE) || !(from->about.ddsCaps.dwCaps & DDSCAPS_TEXTURE) || taken.left < 0 || taken.top < 0 || taken.right > (LONG)from->about.dwWidth ||
		taken.bottom > (LONG)from->about.dwHeight || IsRectEmpty(&taken) || start.x < 0 || start.y < 0)
		return DDERR_INVALIDPARAMS;
	if (!same_format(&to->about.ddpfPixelFormat, &from->about.ddpfPixelFormat))
		return DDERR_UNSUPPORTED;
	load_colors(to, from);
	if (!(from->about.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP))
		return load_levels(to, &start, from, &taken);
	for (DWORD side = DDSCAPS2_CUBEMAP_POSITIVEX; side <= DDSCAPS2_CUBEMAP_NEGATIVEZ; side <<= 1) {
		surface *const target = side_of(to, side), *const source = side_of(from, side);
		const HRESULT status = target && source ? load_levels(target, &start, source, &taken) : D3D_OK;
		if (FAILED(status))
			return status;
	}
	return D3D_OK;
}
