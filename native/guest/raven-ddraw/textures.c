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
