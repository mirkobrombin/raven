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

/* What is asked of a card is answered by the processor, and by Direct3D where it draws. */
static void own_caps(DDCAPS_DX7 *out)
{
	const DWORD surfaces = DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER | DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PALETTE | DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY |
		DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY | DDSCAPS_ZBUFFER | DDSCAPS_MIPMAP | DDSCAPS_LOCALVIDMEM;
	const DWORD copy = DDCAPS_BLT | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY | DDCAPS_BLTCOLORFILL | DDCAPS_BLTDEPTHFILL | DDCAPS_CANCLIP | DDCAPS_CANCLIPSTRETCHED | DDCAPS_CANBLTSYSMEM;
	memset(out, 0, sizeof *out);
	out->dwSize = sizeof *out;
	out->dwCaps = copy | DDCAPS_3D | DDCAPS_GDI | DDCAPS_PALETTE | DDCAPS_PALETTEVSYNC | DDCAPS_READSCANLINE;
	out->dwCaps2 = DDCAPS2_WIDESURFACES | DDCAPS2_CANRENDERWINDOWED | DDCAPS2_FLIPNOVSYNC | DDCAPS2_FLIPINTERVAL | DDCAPS2_PRIMARYGAMMA | DDCAPS2_CANMANAGETEXTURE | DDCAPS2_NOPAGELOCKREQUIRED;
	out->dwCKeyCaps = DDCKEYCAPS_SRCBLT;
	out->dwFXCaps = DDFXCAPS_BLTMIRRORLEFTRIGHT | DDFXCAPS_BLTMIRRORUPDOWN | DDFXCAPS_BLTSHRINKX | DDFXCAPS_BLTSHRINKXN | DDFXCAPS_BLTSHRINKY | DDFXCAPS_BLTSHRINKYN | DDFXCAPS_BLTSTRETCHX |
		DDFXCAPS_BLTSTRETCHXN | DDFXCAPS_BLTSTRETCHY | DDFXCAPS_BLTSTRETCHYN;
	out->dwPalCaps = DDPCAPS_8BIT | DDPCAPS_PRIMARYSURFACE | DDPCAPS_ALLOW256;
	out->dwRops[0] = 1;
	out->dwRops[6] = 0x1000;
	out->dwRops[7] = 0x80000000;
	out->dwSVBCaps = out->dwVSBCaps = out->dwSSBCaps = copy;
	out->dwSVBCKeyCaps = out->dwVSBCKeyCaps = out->dwSSBCKeyCaps = out->dwCKeyCaps;
	out->dwSVBFXCaps = out->dwVSBFXCaps = out->dwSSBFXCaps = out->dwFXCaps;
	for (int at = 0; at < DD_ROP_SPACE; ++at)
		out->dwSVBRops[at] = out->dwVSBRops[at] = out->dwSSBRops[at] = out->dwRops[at];
	out->dwZBufferBitDepths = DDBD_16 | DDBD_24 | DDBD_32;
	out->dwVidMemTotal = video_memory;
	out->dwVidMemFree = video_memory;
	out->dwMaxVisibleOverlays = 0;
	out->ddsCaps.dwCaps = out->ddsOldCaps.dwCaps = surfaces;
	out->ddsCaps.dwCaps2 = DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES;
}

/* What Windows' own drawing without a card can do, which programs read next to the card's. */
static void helper_caps(DDCAPS_DX7 *out)
{
	own_caps(out);
	out->dwCaps = 0xf4c08241;
	out->dwCaps2 = 1;
	out->dwCKeyCaps = 0x200;
	out->dwFXCaps = 0x3fce3;
	out->dwPalCaps = 0x347;
	out->dwRops[7] = 0;
	out->ddsCaps.dwCaps = out->ddsOldCaps.dwCaps = 0x421350;
	out->dwZBufferBitDepths = DDBD_16;
	out->dwVidMemTotal = out->dwVidMemFree = 0;
}

static BOOL caps_size(const DDCAPS *out) { return !out || out->dwSize == sizeof(DDCAPS_DX3) || out->dwSize == sizeof(DDCAPS_DX5) || out->dwSize == sizeof(DDCAPS_DX6) || out->dwSize == sizeof(DDCAPS_DX7); }

static HRESULT WINAPI draw_caps(IDirectDraw7 *self, DDCAPS *card, DDCAPS *helper)
{
	DDCAPS_DX7 caps;
	if ((!card && !helper) || !caps_size(card) || !caps_size(helper))
		return DDERR_INVALIDPARAMS;
	for (int at = 0; at < 2; ++at) {
		DDCAPS *const out = at ? helper : card;
		if (!out)
			continue;
		const DWORD size = out->dwSize;
		(at ? helper_caps : own_caps)(&caps);
		memcpy(out, &caps, size);
		out->dwSize = size;
	}
	return DD_OK;
}

static HRESULT WINAPI draw_mode(IDirectDraw7 *self, DDSURFACEDESC2 *out)
{
	DDSURFACEDESC2 mode;
	if (!out || (out->dwSize != sizeof(DDSURFACEDESC) && out->dwSize != sizeof(DDSURFACEDESC2)))
		return DDERR_INVALIDPARAMS;
	current_mode(draw_of(self), &mode);
	if (out->dwSize == sizeof(DDSURFACEDESC2))
		*out = mode;
	else
		narrow_description(&mode, (DDSURFACEDESC *)out);
	return DD_OK;
}
static HRESULT WINAPI draw_codes(IDirectDraw7 *self, DWORD *count, DWORD *codes)
{
	static const DWORD own[] = {MAKEFOURCC('D', 'X', 'T', '1'), MAKEFOURCC('D', 'X', 'T', '2'), MAKEFOURCC('D', 'X', 'T', '3'), MAKEFOURCC('D', 'X', 'T', '4'), MAKEFOURCC('D', 'X', 'T', '5')};
	if (!count)
		return DDERR_INVALIDPARAMS;
	if (codes)
		memcpy(codes, own, min(*count, ARRAYSIZE(own)) * sizeof *own);
	*count = ARRAYSIZE(own);
	return DD_OK;
}
static HRESULT WINAPI draw_gdi_surface(IDirectDraw7 *self, IDirectDrawSurface7 **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	ENTER;
	*out = draw_of(self)->primary ? surface_face(draw_of(self)->primary, version_of(self)) : NULL;
	ANSWER(*out ? DD_OK : DDERR_NOTFOUND);
}
static HRESULT WINAPI draw_frequency(IDirectDraw7 *self, DWORD *out)
{
	DDSURFACEDESC2 mode;
	if (!out)
		return DDERR_INVALIDPARAMS;
	current_mode(draw_of(self), &mode);
	*out = mode.dwRefreshRate;
	return DD_OK;
}

/* A refresh draws the lines of the screen in most of its time and goes back to the first in the rest. */
enum { DRAWN = 960 };

static HRESULT WINAPI draw_line(IDirectDraw7 *self, DWORD *out)
{
	int gone;
	if (!out)
		return DDERR_INVALIDPARAMS;
	refreshes(&gone);
	*out = (DWORD)(gone * GetSystemMetrics(SM_CYSCREEN) / DRAWN);
	return gone < DRAWN ? DD_OK : DDERR_VERTICALBLANKINPROGRESS;
}
static HRESULT WINAPI draw_blank(IDirectDraw7 *self, WINBOOL *out)
{
	int gone;
	if (!out)
		return DDERR_INVALIDPARAMS;
	refreshes(&gone);
	*out = gone >= DRAWN;
	return DD_OK;
}
static HRESULT WINAPI draw_wait(IDirectDraw7 *self, DWORD flags, HANDLE event)
{
	if (flags & DDWAITVB_BLOCKBEGINEVENT)
		return DDERR_UNSUPPORTED;
	if (flags != DDWAITVB_BLOCKBEGIN && flags != DDWAITVB_BLOCKEND)
		return DDERR_INVALIDPARAMS;
	wait_refresh(refreshes(NULL));
	return DD_OK;
}
static HRESULT WINAPI draw_initialize(IDirectDraw7 *self, GUID *id) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI draw_restore_mode(IDirectDraw7 *self)
{
	ENTER;
	ANSWER(restore_mode(draw_of(self)));
}
static HRESULT WINAPI draw_level(IDirectDraw7 *self, HWND window, DWORD flags)
{
	ENTER;
	ANSWER(set_level(draw_of(self), window, flags));
}
static HRESULT WINAPI draw_set_mode(IDirectDraw7 *self, DWORD width, DWORD height, DWORD depth, DWORD rate, DWORD flags)
{
	ENTER;
	ANSWER(set_mode(draw_of(self), width, height, depth, rate, flags));
}
static HRESULT WINAPI draw_set_mode_1(IDirectDraw *self, DWORD width, DWORD height, DWORD depth) { return draw_set_mode((IDirectDraw7 *)self, width, height, depth, 0, 0); }
static HRESULT WINAPI draw_memory(IDirectDraw7 *self, DDSCAPS2 *caps, DWORD *all, DWORD *unused)
{
	if (!caps || (!all && !unused))
		return DDERR_INVALIDPARAMS;
	if (all)
		*all = video_memory;
	if (unused)
		*unused = video_memory;
	return DD_OK;
}
static HRESULT WINAPI draw_of_dc(IDirectDraw7 *self, HDC dc, IDirectDrawSurface7 **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	ENTER;
	surface *const found = surface_of_dc(draw_of(self), dc);
	*out = found ? surface_face(found, version_of(self)) : NULL;
	ANSWER(*out ? DD_OK : DDERR_NOTFOUND);
}
static HRESULT WINAPI draw_restore(IDirectDraw7 *self)
{
	HRESULT status = DD_OK;
	ENTER;
	for (surface *at = draw_of(self)->surfaces; at; at = at->next)
		if (at->lost && FAILED(restore_surface(at)))
			status = DDERR_WRONGMODE;
	ANSWER(status);
}
static HRESULT WINAPI draw_test(IDirectDraw7 *self) { return DD_OK; }
