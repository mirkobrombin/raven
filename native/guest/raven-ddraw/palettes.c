/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Palettes: up to 256 colours a surface of numbers is shown in. */
#include "directdraw.h"

palette *palette_of(IDirectDrawPalette *face) { return (palette *)face; }

static HRESULT WINAPI palette_query(IDirectDrawPalette *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDirectDrawPalette) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IDirectDrawPalette_AddRef(face);
	return S_OK;
}
static ULONG WINAPI palette_reference(IDirectDrawPalette *face) { return InterlockedIncrement(&palette_of(face)->held); }
static ULONG WINAPI palette_release(IDirectDrawPalette *face)
{
	const LONG left = InterlockedDecrement(&palette_of(face)->held);
	if (!left)
		release(face);
	return left;
}
static HRESULT WINAPI palette_caps(IDirectDrawPalette *face, DWORD *caps)
{
	if (!caps)
		return DDERR_INVALIDPARAMS;
	*caps = palette_of(face)->caps;
	return DD_OK;
}

static BOOL within(const palette *of, DWORD start, DWORD count) { return start < (DWORD)of->count && count <= (DWORD)of->count - start; }

static HRESULT WINAPI palette_get(IDirectDrawPalette *face, DWORD flags, DWORD start, DWORD count, PALETTEENTRY *out)
{
	const palette *const self = palette_of(face);
	if (!out || flags || !within(self, start, count))
		return DDERR_INVALIDPARAMS;
	ENTER;
	if (self->caps & DDPCAPS_8BITENTRIES)
		for (DWORD at = 0; at < count; ++at)
			((BYTE *)out)[at] = self->entries[start + at].peRed;
	else
		memcpy(out, self->entries + start, count * sizeof *out);
	ANSWER(DD_OK);
}

/* The colours of a list as a palette of `caps` keeps them: the first and the last are black and white unless all of them are the program's. */
static void take(palette *self, DWORD start, DWORD count, const PALETTEENTRY *from)
{
	for (DWORD at = 0; at < count; ++at) {
		PALETTEENTRY entry = {0};
		if (self->caps & DDPCAPS_8BITENTRIES)
			entry.peRed = ((const BYTE *)from)[at];
		else
			entry = from[at];
		self->entries[start + at] = entry;
	}
	if (self->caps & DDPCAPS_8BIT && !(self->caps & DDPCAPS_ALLOW256)) {
		self->entries[0] = (PALETTEENTRY){0, 0, 0, self->entries[0].peFlags};
		self->entries[255] = (PALETTEENTRY){255, 255, 255, self->entries[255].peFlags};
	}
	++self->changes;
}

static HRESULT WINAPI palette_set(IDirectDrawPalette *face, DWORD flags, DWORD start, DWORD count, PALETTEENTRY *from)
{
	palette *const self = palette_of(face);
	if (!from || flags || !within(self, start, count))
		return DDERR_INVALIDPARAMS;
	ENTER;
	take(self, start, count, from);
	if (self->screen)
		show_surface(self->screen, NULL);
	ANSWER(DD_OK);
}
static HRESULT WINAPI palette_initialize(IDirectDrawPalette *face, IDirectDraw *owner, DWORD flags, PALETTEENTRY *entries) { return DDERR_ALREADYINITIALIZED; }

static IDirectDrawPaletteVtbl palette_table = {palette_query, palette_reference, palette_release, palette_caps, palette_get, palette_initialize, palette_set};

HRESULT make_palette(DWORD flags, const PALETTEENTRY *entries, IDirectDrawPalette **out)
{
	const DWORD size = flags & (DDPCAPS_1BIT | DDPCAPS_2BIT | DDPCAPS_4BIT | DDPCAPS_8BIT);
	palette *made;
	if (!out || !entries)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (!size || size & (size - 1) || flags & DDPCAPS_PRIMARYSURFACE || (flags & DDPCAPS_8BITENTRIES && flags & DDPCAPS_8BIT))
		return DDERR_INVALIDPARAMS;
	if (!(made = grab(sizeof *made)))
		return DDERR_OUTOFMEMORY;
	made->face.lpVtbl = &palette_table;
	made->held = 1;
	made->caps = flags & ~(DWORD)(DDPCAPS_INITIALIZE | DDPCAPS_ALPHA);
	made->count = size == DDPCAPS_1BIT ? 2 : size == DDPCAPS_2BIT ? 4 : size == DDPCAPS_4BIT ? 16 : 256;
	take(made, 0, made->count, entries);
	*out = &made->face;
	return DD_OK;
}

void palette_colors(const palette *from, RGBQUAD *out)
{
	for (int at = 0; at < 256; ++at)
		out[at] = from ? (RGBQUAD){from->entries[at].peBlue, from->entries[at].peGreen, from->entries[at].peRed, 0} : (RGBQUAD){0};
}
