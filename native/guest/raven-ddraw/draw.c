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

void widen_description(const DDSURFACEDESC *from, DDSURFACEDESC2 *to)
{
	memset(to, 0, sizeof *to);
	memcpy(to, from, offsetof(DDSURFACEDESC, ddsCaps));
	to->dwSize = sizeof *to;
	to->ddsCaps.dwCaps = from->ddsCaps.dwCaps;
	/* The depth of a buffer of distances stands by itself in the shorter structure. */
	if (from->dwFlags & DDSD_ZBUFFERBITDEPTH) {
		const DWORD depth = from->dwZBufferBitDepth;
		to->dwFlags = (to->dwFlags & ~DDSD_ZBUFFERBITDEPTH) | DDSD_PIXELFORMAT;
		to->dwMipMapCount = 0;
		to->ddpfPixelFormat = (DDPIXELFORMAT){sizeof(DDPIXELFORMAT), DDPF_ZBUFFER, 0, {depth}, {0}, {depth == 32 ? ~0U : (1U << depth) - 1}, {0}, {0}};
	}
}
void narrow_description(const DDSURFACEDESC2 *from, DDSURFACEDESC *to)
{
	memcpy(to, from, offsetof(DDSURFACEDESC, ddsCaps));
	to->dwSize = sizeof *to;
	to->ddsCaps.dwCaps = from->ddsCaps.dwCaps;
	if (from->ddpfPixelFormat.dwFlags & DDPF_ZBUFFER) {
		to->dwFlags |= DDSD_ZBUFFERBITDEPTH;
		to->dwZBufferBitDepth = from->ddpfPixelFormat.dwZBufferBitDepth;
	}
}

static HRESULT WINAPI draw_surface(IDirectDraw7 *self, DDSURFACEDESC2 *about, IDirectDrawSurface7 **out, IUnknown *outer)
{
	DDSURFACEDESC2 wide;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (!about || !out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (about->dwSize != (longer(self) ? sizeof(DDSURFACEDESC2) : sizeof(DDSURFACEDESC)))
		return DDERR_INVALIDPARAMS;
	if (longer(self))
		wide = *about;
	else
		widen_description((DDSURFACEDESC *)about, &wide);
	ENTER;
	ANSWER(draw_of(self)->leveled ? create_surface(draw_of(self), &wide, version_of(self), (void **)out) : DDERR_NOCOOPERATIVELEVELSET);
}
static HRESULT WINAPI draw_duplicate(IDirectDraw7 *self, IDirectDrawSurface7 *from, IDirectDrawSurface7 **out)
{
	if (!from || !out)
		return DDERR_INVALIDPARAMS;
	ENTER;
	ANSWER(duplicate_surface(surface_of(from), version_of(self), (void **)out));
}

typedef struct {
	BOOL wide;
	void *context;
	LPDDENUMMODESCALLBACK2 tell;
} mode_teller;

static HRESULT tell_mode(void *context, DDSURFACEDESC2 *mode)
{
	const mode_teller *const teller = context;
	DDSURFACEDESC narrow = {0};
	if (teller->wide)
		return teller->tell(mode, teller->context);
	narrow_description(mode, &narrow);
	return teller->tell((DDSURFACEDESC2 *)&narrow, teller->context);
}
static HRESULT WINAPI draw_modes(IDirectDraw7 *self, DWORD flags, DDSURFACEDESC2 *filter, void *context, LPDDENUMMODESCALLBACK2 tell)
{
	mode_teller teller = {longer(self), context, tell};
	DDSURFACEDESC2 wide;
	if (!tell || flags & ~(DDEDM_REFRESHRATES | DDEDM_STANDARDVGAMODES))
		return DDERR_INVALIDPARAMS;
	if (filter && !longer(self)) {
		widen_description((DDSURFACEDESC *)filter, &wide);
		filter = &wide;
	}
	return each_mode(flags, filter, tell_mode, &teller);
}

static HRESULT WINAPI draw_surfaces(IDirectDraw7 *self, DWORD flags, DDSURFACEDESC2 *like, void *context, LPDDENUMSURFACESCALLBACK7 tell)
{
	DDSURFACEDESC2 wide;
	if (!tell || !(flags & (DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_CANBECREATED)))
		return DDERR_INVALIDPARAMS;
	if (flags & DDENUMSURFACES_CANBECREATED)
		return DDERR_UNSUPPORTED;
	if (like && !longer(self)) {
		widen_description((DDSURFACEDESC *)like, &wide);
		like = &wide;
	}
	ENTER;
	ANSWER(each_surface(draw_of(self), version_of(self), flags, like, context, tell));
}

static HRESULT WINAPI draw_to_gdi(IDirectDraw7 *self) { return draw_of(self)->primary ? DD_OK : DDERR_NOTFOUND; }
