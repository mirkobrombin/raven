/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The DirectDraw object, in the versions of its interface. Those before the fourth describe a surface with the shorter structure. */
#include "direct3d.h"

CRITICAL_SECTION whole;
static draw *all;

void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void release(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

draw *draw_of(void *from) { return ((face *)from)->owner; }
static int version_of(void *from) { return ((face *)from)->version; }
static BOOL longer(void *from) { return version_of(from) >= FACE_4; }

void keep_draw(draw *from) { InterlockedIncrement(&from->kept); }
void unkeep_draw(draw *from)
{
	if (InterlockedDecrement(&from->kept))
		return;
	ENTER;
	for (draw **at = &all; *at; at = &(*at)->next)
		if (*at == from) {
			*at = from->next;
			break;
		}
	LEAVE;
	card_close(from->card);
	release(from);
}

surface *surface_of_dc(draw *only, HDC dc)
{
	for (draw *from = only ? only : all; dc && from; from = only ? NULL : from->next)
		for (surface *at = from->surfaces; at; at = at->next)
			if (at->dc == dc)
				return at;
	return NULL;
}

static const IID *const versions[FACE_COUNT] = {&IID_IDirectDraw, &IID_IDirectDraw2, NULL, &IID_IDirectDraw4, &IID_IDirectDraw7};

void *hold_draw_face(draw *from, face *out)
{
	if (!InterlockedExchangeAdd(&out->held, 1)) {
		InterlockedIncrement(&from->held);
		keep_draw(from);
	}
	return out;
}
void *draw_face(draw *from, int version) { return hold_draw_face(from, &from->faces[version]); }

LONG release_draw_face(face *from)
{
	draw *const owner = from->owner;
	const LONG left = InterlockedDecrement(&from->held);
	if (!left) {
		if (!InterlockedDecrement(&owner->held)) {
			ENTER;
			leave_level(owner);
			LEAVE;
		}
		unkeep_draw(owner);
	}
	return left;
}

static HRESULT WINAPI draw_query(IDirectDraw7 *self, REFIID iid, void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (!iid)
		return DDERR_INVALIDPARAMS;
	if (IsEqualIID(iid, &IID_IUnknown))
		*out = draw_face(draw_of(self), FACE_1);
	for (int version = 0; version < FACE_COUNT && !*out; ++version)
		if (versions[version] && IsEqualIID(iid, versions[version]))
			*out = draw_face(draw_of(self), version);
	return *out ? S_OK : space_query(draw_of(self), iid, out);
}
static ULONG WINAPI draw_reference(IDirectDraw7 *self) { return InterlockedIncrement(&((face *)self)->held); }
static ULONG WINAPI draw_release(IDirectDraw7 *self) { return release_draw_face((face *)self); }

static HRESULT WINAPI draw_compact(IDirectDraw7 *self) { return DD_OK; }
static HRESULT WINAPI draw_clipper(IDirectDraw7 *self, DWORD flags, IDirectDrawClipper **out, IUnknown *outer) { return outer ? CLASS_E_NOAGGREGATION : make_clipper(flags, out); }
static HRESULT WINAPI draw_palette(IDirectDraw7 *self, DWORD flags, PALETTEENTRY *entries, IDirectDrawPalette **out, IUnknown *outer)
{
	if (outer)
		return CLASS_E_NOAGGREGATION;
	return draw_of(self)->leveled ? make_palette(flags, entries, out) : DDERR_NOCOOPERATIVELEVELSET;
}
