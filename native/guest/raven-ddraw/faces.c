/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The interfaces of a surface. The versions before the fourth describe it with the shorter structures. */
#include "direct3d.h"

typedef IDirectDrawSurface7 face7;

static int version_of(void *from) { return ((face *)from)->version; }
static BOOL longer(void *from) { return version_of(from) >= FACE_4; }

static const IID *const versions[FACE_COUNT] = {&IID_IDirectDrawSurface, &IID_IDirectDrawSurface2, &IID_IDirectDrawSurface3, &IID_IDirectDrawSurface4, &IID_IDirectDrawSurface7};

static HRESULT WINAPI surface_query(face7 *self, REFIID iid, void **out)
{
	surface *const from = surface_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (!iid)
		return DDERR_INVALIDPARAMS;
	ENTER;
	if (IsEqualIID(iid, &IID_IUnknown)) {
		*out = surface_face(from, FACE_1);
	} else if (IsEqualIID(iid, &IID_IDirectDrawGammaControl)) {
		if (!from->gamma.held++)
			keep_surface(from);
		*out = &from->gamma;
	}
	for (int version = 0; version < FACE_COUNT && !*out; ++version)
		if (IsEqualIID(iid, versions[version]))
			*out = surface_face(from, version);
	/* The first version of the device is asked of the surface it draws on, by the kind of device. */
	if (!*out && known_device(iid) && !from->owner->modern)
		ANSWER(make_device(from->owner, iid, from, DEVICE_1, out));
	ANSWER(*out ? S_OK : texture_query(from, iid, out));
}
static ULONG WINAPI surface_reference(face7 *self)
{
	ENTER;
	const LONG held = ++((face *)self)->held;
	/* A program may take a reference again on a face it has released, of a surface that came with another. */
	if (held == 1) {
		--((face *)self)->held;
		surface_face(surface_of(self), version_of(self));
	}
	LEAVE;
	return held;
}
static ULONG WINAPI surface_release(face7 *self)
{
	ENTER;
	const LONG left = ((face *)self)->held ? release_face((face *)self) : 0;
	LEAVE;
	return left;
}

/* ---- what hangs on a surface ---- */

static HRESULT WINAPI surface_attach(face7 *self, face7 *what)
{
	surface *const to = surface_of(self), *const hung = surface_of(what);
	if (!hung)
		return DDERR_INVALIDPARAMS;
	if (hung == to)
		return DDERR_CANNOTATTACHSURFACE;
	ENTER;
	for (const attachment *at = to->attached; at; at = at->next)
		if (at->what == hung)
			ANSWER(DDERR_SURFACEALREADYATTACHED);
	const BOOL depth = (hung->about.ddsCaps.dwCaps & DDSCAPS_ZBUFFER) != 0, level = hung->about.ddsCaps.dwCaps & to->about.ddsCaps.dwCaps & DDSCAPS_TEXTURE && hung->about.dwWidth < to->about.dwWidth;
	if ((!depth && !level) || (depth && (hung->about.dwWidth != to->about.dwWidth || hung->about.dwHeight != to->about.dwHeight)))
		ANSWER(DDERR_CANNOTATTACHSURFACE);
	ANSWER(attach(to, hung, version_of(what), FALSE));
}
static HRESULT WINAPI surface_detach(face7 *self, DWORD flags, face7 *what)
{
	surface *const from = surface_of(self), *const hung = surface_of(what);
	if (flags)
		return DDERR_INVALIDPARAMS;
	ENTER;
	HRESULT status = what ? DDERR_SURFACENOTATTACHED : DD_OK;
	for (attachment **at = &from->attached; *at;) {
		attachment *const now = *at;
		if (what && now->what != hung) {
			at = &now->next;
			continue;
		}
		if (now->own) {
			if (what)
				ANSWER(DDERR_CANNOTDETACHSURFACE);
			at = &now->next;
			continue;
		}
		*at = now->next;
		release_face(&now->what->faces[now->version]);
		release(now);
		status = DD_OK;
		if (what)
			break;
	}
	ANSWER(status);
}
static HRESULT WINAPI surface_each(face7 *self, void *context, LPDDENUMSURFACESCALLBACK7 tell)
{
	surface *const from = surface_of(self);
	if (!tell)
		return DDERR_INVALIDPARAMS;
	ENTER;
	for (attachment *at = from->attached, *next; at; at = next) {
		next = at->next;
		if (tell_surface(at->what, version_of(self), context, tell) == DDENUMRET_CANCEL)
			break;
	}
	ANSWER(DD_OK);
}

static BOOL has_caps(const surface *what, const DDSCAPS2 *wanted, BOOL wide)
{
	const DDSCAPS2 *const caps = &what->about.ddsCaps;
	return (caps->dwCaps & wanted->dwCaps) == wanted->dwCaps && (!wide || (caps->dwCaps2 & wanted->dwCaps2) == wanted->dwCaps2);
}
static HRESULT WINAPI surface_attached(face7 *self, DDSCAPS2 *wanted, face7 **out)
{
	surface *const from = surface_of(self);
	surface *found = NULL;
	if (!wanted || !out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	ENTER;
	/* From one of the surfaces that take turns the way leads to the next. */
	if (from->back && has_caps(from->back, wanted, longer(self)))
		found = from->back;
	for (const attachment *at = from->attached; at && !found; at = at->next)
		if (has_caps(at->what, wanted, longer(self)))
			found = at->what;
	*out = found ? surface_face(found, version_of(self)) : NULL;
	ANSWER(found ? DD_OK : DDERR_NOTFOUND);
}

/* ---- drawing ---- */

static HRESULT WINAPI surface_blt(face7 *self, RECT *target, face7 *from, RECT *source, DWORD flags, DDBLTFX *effects)
{
	ENTER;
	ANSWER(copy_surface(surface_of(self), target, surface_of(from), source, flags, effects));
}
static HRESULT WINAPI surface_batch(face7 *self, DDBLTBATCH *list, DWORD count, DWORD flags) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI surface_fast(face7 *self, DWORD x, DWORD y, face7 *from, RECT *source, DWORD flags)
{
	ENTER;
	ANSWER(copy_fast(surface_of(self), x, y, surface_of(from), source, flags));
}
static HRESULT WINAPI surface_flip(face7 *self, face7 *target, DWORD flags)
{
	ENTER;
	ANSWER(flip_surface(surface_of(self), surface_of(target), flags));
}
static HRESULT WINAPI surface_blt_status(face7 *self, DWORD flags) { return flags == DDGBS_CANBLT || flags == DDGBS_ISBLTDONE ? DD_OK : DDERR_INVALIDPARAMS; }
static HRESULT WINAPI surface_flip_status(face7 *self, DWORD flags) { return flags == DDGFS_CANFLIP || flags == DDGFS_ISFLIPDONE ? DD_OK : DDERR_INVALIDPARAMS; }
static HRESULT WINAPI surface_get_dc(face7 *self, HDC *out)
{
	surface *const from = surface_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	ENTER;
	if (from->emptied || from->lost)
		ANSWER(DDERR_SURFACELOST);
	if (from->dc)
		ANSWER(DDERR_DCALREADYCREATED);
	ANSWER(begin_dc(from, out));
}
static HRESULT WINAPI surface_release_dc(face7 *self, HDC dc)
{
	surface *const from = surface_of(self);
	ENTER;
	if (!from->dc || from->dc != dc)
		ANSWER(from->dc ? DDERR_INVALIDPARAMS : DDERR_NODC);
	end_dc(from);
	++from->store.written;
	++from->changes;
	show_surface(from, NULL);
	ANSWER(DD_OK);
}
static HRESULT WINAPI surface_lock(face7 *self, RECT *part, DDSURFACEDESC2 *out, DWORD flags, HANDLE event)
{
	ENTER;
	ANSWER(lock_surface(surface_of(self), part, version_of(self), out, flags));
}
static HRESULT WINAPI surface_unlock(face7 *self, RECT *part)
{
	ENTER;
	ANSWER(unlock_surface(surface_of(self), part, version_of(self)));
}

/* ---- what a surface is ---- */

static HRESULT WINAPI surface_caps(face7 *self, DDSCAPS2 *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	if (longer(self))
		*out = surface_of(self)->about.ddsCaps;
	else
		out->dwCaps = surface_of(self)->about.ddsCaps.dwCaps;
	return DD_OK;
}
static HRESULT WINAPI surface_format(face7 *self, DDPIXELFORMAT *out)
{
	if (!out || out->dwSize != sizeof *out)
		return DDERR_INVALIDPARAMS;
	*out = surface_of(self)->about.ddpfPixelFormat;
	return DD_OK;
}
static HRESULT WINAPI surface_describe(face7 *self, DDSURFACEDESC2 *out)
{
	if (!out || out->dwSize != (longer(self) ? sizeof(DDSURFACEDESC2) : sizeof(DDSURFACEDESC)))
		return DDERR_INVALIDPARAMS;
	ENTER;
	if (longer(self))
		*out = surface_of(self)->about;
	else
		narrow_description(&surface_of(self)->about, (DDSURFACEDESC *)out);
	ANSWER(DD_OK);
}
static HRESULT WINAPI surface_redescribe(face7 *self, DDSURFACEDESC2 *about, DWORD flags)
{
	surface *const to = surface_of(self);
	const size_t size = longer(self) ? sizeof(DDSURFACEDESC2) : sizeof(DDSURFACEDESC);
	if (!about || flags || about->dwSize != size || !(about->dwFlags & DDSD_LPSURFACE) || !about->lpSurface || about->dwFlags & (DDSD_CAPS | DDSD_BACKBUFFERCOUNT))
		return DDERR_INVALIDPARAMS;
	if (!(to->about.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) || to->about.ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE)
		return DDERR_INVALIDSURFACETYPE;
	ENTER;
	if (to->dc || to->locked_count)
		ANSWER(DDERR_SURFACEBUSY);
	int pitch = to->store.pitch;
	if (about->dwFlags & DDSD_PITCH)
		pitch = about->lPitch;
	forget_card(to);
	drop_pixels(&to->store);
	if (about->dwFlags & DDSD_WIDTH)
		to->about.dwWidth = about->dwWidth;
	if (about->dwFlags & DDSD_HEIGHT)
		to->about.dwHeight = about->dwHeight;
	if (about->dwFlags & DDSD_PIXELFORMAT) {
		memcpy(&to->about.ddpfPixelFormat, &about->ddpfPixelFormat, sizeof about->ddpfPixelFormat);
	}
	to->store.bits = about->lpSurface;
	to->store.pitch = pitch;
	to->store.size = pitch * (int)to->about.dwHeight;
	to->about.lPitch = pitch;
	++to->changes;
	ANSWER(DD_OK);
}
static HRESULT WINAPI surface_initialize(face7 *self, IDirectDraw *owner, DDSURFACEDESC2 *about) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI surface_lost(face7 *self) { return surface_of(self)->lost ? DDERR_SURFACELOST : DD_OK; }
static HRESULT WINAPI surface_restore(face7 *self)
{
	surface *const from = surface_of(self);
	ENTER;
	const HRESULT status = restore_surface(from);
	/* The surfaces that take turns with it come back together. */
	for (surface *at = from->back; at && at != from && SUCCEEDED(status); at = at->back)
		restore_surface(at);
	ANSWER(status);
}
static HRESULT WINAPI surface_owner(face7 *self, void **out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	/* The third version of the surface came with the second of the object. */
	*out = draw_face(surface_of(self)->owner, version_of(self) == FACE_3 ? FACE_2 : version_of(self));
	return DD_OK;
}

/* ---- keys, colours and clippers ---- */

typedef struct {
	DWORD which, described;
	size_t place;
} key_place;

static const key_place *key_of(DWORD flags)
{
	static const key_place places[] = {{DDCKEY_SRCBLT, DDSD_CKSRCBLT, offsetof(DDSURFACEDESC2, ddckCKSrcBlt)}, {DDCKEY_DESTBLT, DDSD_CKDESTBLT, offsetof(DDSURFACEDESC2, ddckCKDestBlt)},
		{DDCKEY_SRCOVERLAY, DDSD_CKSRCOVERLAY, offsetof(DDSURFACEDESC2, ddckCKSrcOverlay)}, {DDCKEY_DESTOVERLAY, DDSD_CKDESTOVERLAY, offsetof(DDSURFACEDESC2, ddckCKDestOverlay)}};
	for (int at = 0; at < (int)ARRAYSIZE(places); ++at)
		if ((flags & ~(DWORD)DDCKEY_COLORSPACE) == places[at].which)
			return &places[at];
	return NULL;
}
static HRESULT WINAPI surface_get_key(face7 *self, DWORD flags, DDCOLORKEY *out)
{
	const surface *const from = surface_of(self);
	const key_place *const place = key_of(flags);
	if (!place || !out)
		return DDERR_INVALIDPARAMS;
	if (!(from->about.dwFlags & place->described))
		return DDERR_NOCOLORKEY;
	memcpy(out, (const BYTE *)&from->about + place->place, sizeof *out);
	return DD_OK;
}
static HRESULT WINAPI surface_set_key(face7 *self, DWORD flags, DDCOLORKEY *key)
{
	surface *const to = surface_of(self);
	const key_place *const place = key_of(flags);
	if (!place)
		return DDERR_INVALIDPARAMS;
	ENTER;
	if (key) {
		DDCOLORKEY kept = *key;
		/* Without the flag of a range the one colour counts. */
		if (!(flags & DDCKEY_COLORSPACE))
			kept.dwColorSpaceHighValue = kept.dwColorSpaceLowValue;
		memcpy((BYTE *)&to->about + place->place, &kept, sizeof kept);
		to->about.dwFlags |= place->described;
	} else {
		to->about.dwFlags &= ~place->described;
	}
	++to->changes;
	ANSWER(DD_OK);
}
static HRESULT WINAPI surface_get_clipper(face7 *self, IDirectDrawClipper **out)
{
	const surface *const from = surface_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = from->clip ? &from->clip->face : NULL;
	if (!*out)
		return DDERR_NOCLIPPERATTACHED;
	IDirectDrawClipper_AddRef(*out);
	return DD_OK;
}
static HRESULT WINAPI surface_set_clipper(face7 *self, IDirectDrawClipper *with)
{
	surface *const to = surface_of(self);
	ENTER;
	clipper *const before = to->clip;
	if (!with && !before)
		ANSWER(DDERR_NOCLIPPERATTACHED);
	if (with)
		IDirectDrawClipper_AddRef(with);
	to->clip = with ? clipper_of(with) : NULL;
	if (before)
		IDirectDrawClipper_Release(&before->face);
	ANSWER(DD_OK);
}
static HRESULT WINAPI surface_get_palette(face7 *self, IDirectDrawPalette **out)
{
	const surface *const from = surface_of(self);
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = from->colors ? &from->colors->face : NULL;
	if (!*out)
		return DDERR_NOPALETTEATTACHED;
	IDirectDrawPalette_AddRef(*out);
	return DD_OK;
}
static HRESULT WINAPI surface_set_palette(face7 *self, IDirectDrawPalette *with)
{
	surface *const to = surface_of(self);
	ENTER;
	palette *const before = to->colors;
	if (with && !(to->about.ddpfPixelFormat.dwFlags & DDPF_PALETTEINDEXED8))
		ANSWER(DDERR_INVALIDPIXELFORMAT);
	if (!with && !before)
		ANSWER(DDERR_NOPALETTEATTACHED);
	if (with)
		IDirectDrawPalette_AddRef(with);
	to->colors = with ? palette_of(with) : NULL;
	if (before) {
		if (before->screen == to)
			before->screen = NULL;
		IDirectDrawPalette_Release(&before->face);
	}
	if (to == to->owner->primary) {
		if (with)
			to->colors->screen = to;
		show_surface(to, NULL);
	}
	ANSWER(DD_OK);
}

/* ---- overlays, which no card of today has ---- */

static HRESULT WINAPI surface_dirty(face7 *self, RECT *part) { return DDERR_INVALIDPARAMS; }
static HRESULT WINAPI surface_orders(face7 *self, DWORD flags, void *context, LPDDENUMSURFACESCALLBACK7 tell) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI surface_position(face7 *self, LONG *x, LONG *y) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT WINAPI surface_move(face7 *self, LONG x, LONG y) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT WINAPI surface_overlay(face7 *self, RECT *source, face7 *on, RECT *target, DWORD flags, DDOVERLAYFX *effects) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT WINAPI surface_overlay_display(face7 *self, DWORD flags) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI surface_overlay_order(face7 *self, DWORD flags, face7 *reference) { return DDERR_NOTAOVERLAYSURFACE; }

/* ---- what programs keep with a surface ---- */

static HRESULT WINAPI surface_page_lock(face7 *self, DWORD flags) { return DD_OK; }
static HRESULT WINAPI surface_page_unlock(face7 *self, DWORD flags) { return DD_OK; }

static HRESULT WINAPI surface_free_data(face7 *self, REFGUID tag)
{
	ENTER;
	for (private_data **at = &surface_of(self)->data; *at; at = &(*at)->next)
		if (IsEqualGUID(&(*at)->tag, tag)) {
			private_data *const gone = *at;
			*at = gone->next;
			if (gone->flags & DDSPD_IUNKNOWNPOINTER)
				IUnknown_Release(*(IUnknown **)gone->data);
			release(gone);
			ANSWER(DD_OK);
		}
	ANSWER(DDERR_NOTFOUND);
}
static HRESULT WINAPI surface_set_data(face7 *self, REFGUID tag, void *data, DWORD size, DWORD flags)
{
	surface *const to = surface_of(self);
	const BOOL object = (flags & DDSPD_IUNKNOWNPOINTER) != 0;
	if (!data || (object && size != sizeof(void *)))
		return DDERR_INVALIDPARAMS;
	private_data *const made = grab(sizeof *made + size);
	if (!made)
		return DDERR_OUTOFMEMORY;
	*made = (private_data){.tag = *tag, .flags = flags, .size = size, .change = to->changes};
	memcpy(made->data, object ? (void *)&data : data, size);
	if (object)
		IUnknown_AddRef((IUnknown *)data);
	ENTER;
	surface_free_data(self, tag);
	made->next = to->data;
	to->data = made;
	ANSWER(DD_OK);
}
static HRESULT WINAPI surface_get_data(face7 *self, REFGUID tag, void *out, DWORD *size)
{
	const surface *const from = surface_of(self);
	if (!size)
		return DDERR_INVALIDPARAMS;
	ENTER;
	const private_data *at = from->data;
	while (at && !IsEqualGUID(&at->tag, tag))
		at = at->next;
	if (!at)
		ANSWER(DDERR_NOTFOUND);
	if (at->flags & DDSPD_VOLATILE && at->change != (DWORD)from->changes)
		ANSWER(DDERR_EXPIRED);
	const DWORD room = *size;
	*size = at->size;
	if (room < at->size)
		ANSWER(DDERR_MOREDATA);
	if (!out)
		ANSWER(DDERR_INVALIDPARAMS);
	memcpy(out, at->data, at->size);
	ANSWER(DD_OK);
}
static HRESULT WINAPI surface_unique(face7 *self, DWORD *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = surface_of(self)->changes;
	return DD_OK;
}
static HRESULT WINAPI surface_change(face7 *self)
{
	InterlockedIncrement(&surface_of(self)->changes);
	return DD_OK;
}

static BOOL managed(const surface *what) { return (what->about.ddsCaps.dwCaps2 & (DDSCAPS2_TEXTUREMANAGE | DDSCAPS2_D3DTEXTUREMANAGE)) != 0; }

static HRESULT WINAPI surface_set_priority(face7 *self, DWORD priority)
{
	if (!managed(surface_of(self)) || surface_of(self)->root != surface_of(self))
		return DDERR_INVALIDOBJECT;
	surface_of(self)->priority = priority;
	return DD_OK;
}
static HRESULT WINAPI surface_get_priority(face7 *self, DWORD *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	if (!managed(surface_of(self)) || surface_of(self)->root != surface_of(self))
		return DDERR_INVALIDOBJECT;
	*out = surface_of(self)->priority;
	return DD_OK;
}
static HRESULT WINAPI surface_set_detail(face7 *self, DWORD level)
{
	if (!managed(surface_of(self)) || surface_of(self)->root != surface_of(self))
		return DDERR_INVALIDOBJECT;
	if (level >= max(surface_of(self)->about.dwMipMapCount, 1U))
		return DDERR_INVALIDPARAMS;
	surface_of(self)->lod = level;
	return DD_OK;
}
static HRESULT WINAPI surface_get_detail(face7 *self, DWORD *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	if (!managed(surface_of(self)) || surface_of(self)->root != surface_of(self))
		return DDERR_INVALIDOBJECT;
	*out = surface_of(self)->lod;
	return DD_OK;
}

/* Each version adds functions at the end of the one before. */
static const IDirectDrawSurface7Vtbl surface_table = {surface_query, surface_reference, surface_release, surface_attach, surface_dirty, surface_blt, surface_batch, surface_fast, surface_detach, surface_each, surface_orders,
	surface_flip, surface_attached, surface_blt_status, surface_caps, surface_get_clipper, surface_get_key, surface_get_dc, surface_flip_status, surface_position, surface_get_palette, surface_format, surface_describe,
	surface_initialize, surface_lost, surface_lock, surface_release_dc, surface_restore, surface_set_clipper, surface_set_key, surface_move, surface_set_palette, surface_unlock, surface_overlay, surface_overlay_display,
	surface_overlay_order, surface_owner, surface_page_lock, surface_page_unlock, surface_redescribe, surface_set_data, surface_get_data, surface_free_data, surface_unique, surface_change, surface_set_priority,
	surface_get_priority, surface_set_detail, surface_get_detail};

/* ---- the brightness of the screen ---- */

static HRESULT WINAPI gamma_query(IDirectDrawGammaControl *self, REFIID iid, void **out)
{
	surface *const from = surface_of(self);
	return surface_query((face7 *)&from->faces[FACE_7], iid, out);
}
static ULONG WINAPI gamma_reference(IDirectDrawGammaControl *self)
{
	ENTER;
	const LONG held = ++((face *)self)->held;
	LEAVE;
	return held;
}
static ULONG WINAPI gamma_release(IDirectDrawGammaControl *self) { return surface_release((face7 *)self); }

/* The screen's own curves belong to the desktop, which other programs share: a program's are kept and read back. */
static HRESULT WINAPI gamma_get(IDirectDrawGammaControl *self, DWORD flags, DDGAMMARAMP *out)
{
	const surface *const from = surface_of(self);
	if (!out || flags)
		return DDERR_INVALIDPARAMS;
	if (from->curves)
		*out = *from->curves;
	else
		for (int at = 0; at < 256; ++at)
			out->red[at] = out->green[at] = out->blue[at] = (WORD)(at * 0x101);
	return DD_OK;
}
static HRESULT WINAPI gamma_set(IDirectDrawGammaControl *self, DWORD flags, DDGAMMARAMP *curves)
{
	surface *const to = surface_of(self);
	if (!curves || flags & ~(DWORD)DDSGR_CALIBRATE)
		return DDERR_INVALIDPARAMS;
	ENTER;
	if (!to->curves && !(to->curves = grab(sizeof *to->curves)))
		ANSWER(DDERR_OUTOFMEMORY);
	*to->curves = *curves;
	ANSWER(DD_OK);
}

static const IDirectDrawGammaControlVtbl gamma_table = {gamma_query, gamma_reference, gamma_release, gamma_get, gamma_set};

void set_faces(surface *made)
{
	for (int version = 0; version < FACE_COUNT; ++version)
		made->faces[version] = (face){&surface_table, made, 0, version};
	made->gamma = (face){&gamma_table, made, 0, FACE_7};
}
