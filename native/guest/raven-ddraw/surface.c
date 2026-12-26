/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Surfaces: how they are made, with the ones that come with them, and how long they live. */
#include "direct3d.h"

/* ---- life ---- */

static void drop_data(surface *self)
{
	while (self->data) {
		private_data *const gone = self->data;
		self->data = gone->next;
		if (gone->flags & DDSPD_IUNKNOWNPOINTER)
			IUnknown_Release(*(IUnknown **)gone->data);
		release(gone);
	}
}

static void unlist(surface *self)
{
	if (self->previous)
		self->previous->next = self->next;
	else if (self->owner->surfaces == self)
		self->owner->surfaces = self->next;
	if (self->next)
		self->next->previous = self->previous;
	self->next = self->previous = NULL;
}

static void discard(surface *self)
{
	draw *const owner = self->owner;
	release(self->curves);
	release(self);
	unkeep_draw(owner);
}

/* Gives up what a surface holds. Its block goes with the last reference: some programs release a back buffer after the front one it came with. */
static void empty(surface *self)
{
	draw *const owner = self->owner;
	if (self->emptied)
		return;
	self->emptied = TRUE;
	if (owner->primary == self)
		owner->primary = NULL;
	unlist(self);
	drop_data(self);
	if (self->colors) {
		if (self->colors->screen == self)
			self->colors->screen = NULL;
		IDirectDrawPalette_Release(&self->colors->face);
	}
	if (self->clip)
		IDirectDrawClipper_Release(&self->clip->face);
	self->colors = NULL;
	self->clip = NULL;
	end_dc(self);
	forget_card(self);
	forget_object(self);
	drop_pixels(&self->store);
	while (self->attached) {
		attachment *const gone = self->attached;
		self->attached = gone->next;
		if (gone->own) {
			gone->what->root = gone->what;
			empty(gone->what);
			/* A program that released it once too often has taken the reference of this one. */
			if (gone->what->faces[gone->version].held)
				release_face(&gone->what->faces[gone->version]);
			else if (!gone->what->held)
				discard(gone->what);
		} else {
			release_face(&gone->what->faces[gone->version]);
		}
		release(gone);
	}
	self->locked_count = 0;
}

void keep_surface(surface *from) { ++from->held; }
void drop_surface(surface *from)
{
	if (--from->held)
		return;
	/* One that came with another lives as long as that one. */
	if (from->root != from)
		return;
	empty(from);
	discard(from);
}

surface *surface_of(void *from) { return from ? ((face *)from)->owner : NULL; }

void *surface_face(surface *from, int version)
{
	face *const out = &from->faces[version];
	if (!out->held++) {
		keep_surface(from);
		if (version >= FACE_4)
			draw_face(from->owner, version);
	}
	return out;
}

LONG release_face(face *from)
{
	surface *const self = from->owner;
	if (!from->held)
		return 0;
	const LONG left = --from->held;
	if (!left) {
		draw *const owner = self->owner;
		/* The last versions keep the object they came from. */
		const BOOL keeps = from->version >= FACE_4 && from != &self->gamma;
		void *const owner_face = &owner->faces[keeps ? from->version : 0];
		keep_draw(owner);
		drop_surface(self);
		if (keeps)
			IUnknown_Release((IUnknown *)owner_face);
		unkeep_draw(owner);
	}
	return left;
}

/* ---- making ---- */

static surface *new_surface(draw *owner, const DDSURFACEDESC2 *about, int version)
{
	surface *const made = grab(sizeof *made);
	if (!made)
		return NULL;
	set_faces(made);
	made->owner = owner;
	made->root = made;
	made->version = version;
	made->about = *about;
	made->next = owner->surfaces;
	if (made->next)
		made->next->previous = made;
	owner->surfaces = made;
	keep_draw(owner);
	return made;
}

/* Fills the description from the pixels there are. */
static void describe_pixels(surface *self)
{
	DDSURFACEDESC2 *const about = &self->about;
	about->dwFlags &= ~(DWORD)(DDSD_PITCH | DDSD_LINEARSIZE | DDSD_LPSURFACE);
	about->dwFlags |= DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
	about->lpSurface = NULL;
	if (block_bytes(&about->ddpfPixelFormat)) {
		about->dwFlags |= DDSD_LINEARSIZE;
		about->dwLinearSize = self->store.size;
	} else {
		about->dwFlags |= DDSD_PITCH;
		about->lPitch = self->store.pitch;
	}
}

static HRESULT add_pixels(surface *self)
{
	const HRESULT status = make_pixels(&self->store, &self->about.ddpfPixelFormat, self->about.dwWidth, self->about.dwHeight, !(self->about.ddsCaps.dwCaps & (DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER)));
	if (SUCCEEDED(status))
		describe_pixels(self);
	return status;
}

HRESULT attach(surface *to, surface *what, int version, BOOL own)
{
	attachment *const made = grab(sizeof *made), **at = &to->attached;
	if (!made)
		return DDERR_OUTOFMEMORY;
	*made = (attachment){NULL, what, version, own};
	while (*at)
		at = &(*at)->next;
	*at = made;
	surface_face(what, version);
	if (own)
		what->root = to->root;
	return DD_OK;
}

/* The smaller pictures of a texture, each hanging on the one before. */
static HRESULT add_levels(surface *top)
{
	DDSURFACEDESC2 about = top->about;
	surface *above = top;
	for (DWORD left = about.dwMipMapCount; left > 1; --left) {
		about.dwWidth = max(about.dwWidth / 2, 1U);
		about.dwHeight = max(about.dwHeight / 2, 1U);
		about.dwMipMapCount = left - 1;
		about.ddsCaps.dwCaps2 |= DDSCAPS2_MIPMAPSUBLEVEL;
		surface *const level = new_surface(top->owner, &about, top->version);
		if (!level)
			return DDERR_OUTOFMEMORY;
		HRESULT status = attach(above, level, top->version, TRUE);
		if (SUCCEEDED(status))
			status = add_pixels(level);
		if (FAILED(status))
			return status;
		above = level;
	}
	return DD_OK;
}

static HRESULT add_sides(surface *top)
{
	static const DWORD sides[] = {DDSCAPS2_CUBEMAP_NEGATIVEX, DDSCAPS2_CUBEMAP_POSITIVEY, DDSCAPS2_CUBEMAP_NEGATIVEY, DDSCAPS2_CUBEMAP_POSITIVEZ, DDSCAPS2_CUBEMAP_NEGATIVEZ};
	const DWORD wanted = top->sides;
	for (int at = 0; at < (int)ARRAYSIZE(sides); ++at) {
		DDSURFACEDESC2 about = top->about;
		if (!(wanted & sides[at]))
			continue;
		about.ddsCaps.dwCaps2 = (about.ddsCaps.dwCaps2 & ~(DWORD)DDSCAPS2_CUBEMAP_ALLFACES) | sides[at];
		surface *const side = new_surface(top->owner, &about, top->version);
		if (!side)
			return DDERR_OUTOFMEMORY;
		side->side = at + 1;
		HRESULT status = attach(top, side, top->version, TRUE);
		if (SUCCEEDED(status))
			status = add_pixels(side);
		if (SUCCEEDED(status))
			status = add_levels(side);
		if (FAILED(status))
			return status;
	}
	return DD_OK;
}

/* The surfaces that take turns on the screen: each one leads to the next, and the last one back to the front. */
static HRESULT add_chain(surface *front, DWORD count)
{
	surface *before = front;
	for (DWORD at = 0; at < count; ++at) {
		DDSURFACEDESC2 about = front->about;
		about.dwFlags &= ~(DWORD)DDSD_BACKBUFFERCOUNT;
		about.dwBackBufferCount = 0;
		about.ddsCaps.dwCaps &= ~(DWORD)(DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE);
		if (!at)
			about.ddsCaps.dwCaps |= DDSCAPS_BACKBUFFER;
		surface *const back = new_surface(front->owner, &about, front->version);
		if (!back)
			return DDERR_OUTOFMEMORY;
		HRESULT status = attach(front, back, front->version, TRUE);
		if (SUCCEEDED(status))
			status = add_pixels(back);
		if (FAILED(status))
			return status;
		before->back = back;
		before = back;
	}
	before->back = front;
	return DD_OK;
}

static HRESULT judge(const draw *owner, DDSURFACEDESC2 *about)
{
	DDSCAPS2 *const caps = &about->ddsCaps;
	const DWORD places = caps->dwCaps & (DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY);
	const BOOL primary = (caps->dwCaps & DDSCAPS_PRIMARYSURFACE) != 0, chain = (caps->dwCaps & DDSCAPS_FLIP) != 0;
	if (!(about->dwFlags & DDSD_CAPS))
		memset(caps, 0, sizeof *caps);
	if (caps->dwCaps & DDSCAPS_OVERLAY)
		return DDERR_NOOVERLAYHW;
	if (caps->dwCaps & (DDSCAPS_BACKBUFFER | DDSCAPS_FRONTBUFFER) || places == (DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY))
		return DDERR_INVALIDCAPS;
	if (caps->dwCaps2 & (DDSCAPS2_TEXTUREMANAGE | DDSCAPS2_D3DTEXTUREMANAGE) && (places || !(caps->dwCaps & DDSCAPS_TEXTURE)))
		return DDERR_INVALIDCAPS;
	if (caps->dwCaps & DDSCAPS_MIPMAP && !(caps->dwCaps & DDSCAPS_TEXTURE))
		return DDERR_INVALIDCAPS;
	if (caps->dwCaps2 & DDSCAPS2_CUBEMAP && (!(caps->dwCaps & DDSCAPS_TEXTURE) || !(caps->dwCaps & DDSCAPS_COMPLEX)))
		return DDERR_INVALIDCAPS;
	if (primary ? about->dwFlags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT) : (about->dwFlags & (DDSD_WIDTH | DDSD_HEIGHT)) != (DDSD_WIDTH | DDSD_HEIGHT) || !about->dwWidth || !about->dwHeight)
		return DDERR_INVALIDPARAMS;
	if (chain && (!(caps->dwCaps & DDSCAPS_COMPLEX) || !(about->dwFlags & DDSD_BACKBUFFERCOUNT) || !about->dwBackBufferCount))
		return DDERR_INVALIDCAPS;
	if (!chain && about->dwFlags & DDSD_BACKBUFFERCOUNT && about->dwBackBufferCount)
		return DDERR_INVALIDCAPS;
	if (primary && chain && !(owner->level & DDSCL_EXCLUSIVE))
		return DDERR_NOEXCLUSIVEMODE;
	if (primary && owner->primary)
		return DDERR_PRIMARYSURFACEALREADYEXISTS;
	if (caps->dwCaps & DDSCAPS_ZBUFFER && !(about->dwFlags & DDSD_PIXELFORMAT))
		return DDERR_INVALIDPARAMS;
	if (about->dwFlags & DDSD_PIXELFORMAT && !known_format(&about->ddpfPixelFormat))
		return DDERR_INVALIDPIXELFORMAT;
	return DD_OK;
}

static DWORD all_levels(DWORD width, DWORD height)
{
	DWORD count = 1;
	for (; width > 1 || height > 1; width /= 2, height /= 2)
		++count;
	return count;
}

/* The caps as the surface has them: where it lies, and what it is among those made with it. */
static void complete(const draw *owner, DDSURFACEDESC2 *about)
{
	DDSCAPS2 *const caps = &about->ddsCaps;
	const BOOL managed = (caps->dwCaps2 & (DDSCAPS2_TEXTUREMANAGE | DDSCAPS2_D3DTEXTUREMANAGE)) != 0;
	about->dwSize = sizeof *about;
	if (caps->dwCaps & DDSCAPS_PRIMARYSURFACE) {
		DDSURFACEDESC2 mode;
		current_mode(owner, &mode);
		about->dwWidth = mode.dwWidth;
		about->dwHeight = mode.dwHeight;
		caps->dwCaps |= DDSCAPS_VISIBLE | (caps->dwCaps & DDSCAPS_FLIP ? DDSCAPS_FRONTBUFFER : 0);
	}
	if (!(about->dwFlags & DDSD_PIXELFORMAT))
		screen_format(owner, &about->ddpfPixelFormat);
	about->ddpfPixelFormat.dwSize = sizeof about->ddpfPixelFormat;
	if (managed)
		caps->dwCaps |= DDSCAPS_SYSTEMMEMORY;
	else if (!(caps->dwCaps & DDSCAPS_SYSTEMMEMORY))
		caps->dwCaps = (caps->dwCaps | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM) & ~(DWORD)DDSCAPS_NONLOCALVIDMEM;
	if (caps->dwCaps & DDSCAPS_MIPMAP) {
		const DWORD most = all_levels(about->dwWidth, about->dwHeight);
		if (!(about->dwFlags & DDSD_MIPMAPCOUNT) || !about->dwMipMapCount)
			about->dwMipMapCount = caps->dwCaps & DDSCAPS_COMPLEX ? most : 1;
		about->dwMipMapCount = min(about->dwMipMapCount, most);
		about->dwFlags |= DDSD_MIPMAPCOUNT;
	} else {
		about->dwFlags &= ~(DWORD)DDSD_MIPMAPCOUNT;
		about->dwMipMapCount = 0;
	}
	if (!(about->dwFlags & DDSD_CKSRCBLT))
		about->ddckCKSrcBlt = (DDCOLORKEY){0};
}

HRESULT create_surface(draw *owner, const DDSURFACEDESC2 *wanted, int version, void **out)
{
	DDSURFACEDESC2 about = *wanted;
	const HRESULT judged = judge(owner, &about);
	if (FAILED(judged))
		return judged;
	complete(owner, &about);
	DWORD sides = 0;
	if (about.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP) {
		sides = about.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP_ALLFACES;
		about.ddsCaps.dwCaps2 = (about.ddsCaps.dwCaps2 & ~(DWORD)DDSCAPS2_CUBEMAP_ALLFACES) | DDSCAPS2_CUBEMAP_POSITIVEX;
	}
	surface *const made = new_surface(owner, &about, version);
	if (!made)
		return DDERR_OUTOFMEMORY;
	made->sides = sides;
	keep_surface(made);
	HRESULT status;
	if (about.dwFlags & DDSD_LPSURFACE && about.lpSurface && about.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) {
		made->store.bits = about.lpSurface;
		made->store.pitch = about.lPitch;
		made->store.size = block_bytes(&about.ddpfPixelFormat) ? (int)about.dwLinearSize : about.lPitch * (int)about.dwHeight;
		describe_pixels(made);
		status = DD_OK;
	} else {
		status = add_pixels(made);
	}
	if (SUCCEEDED(status))
		status = add_levels(made);
	if (SUCCEEDED(status))
		status = add_sides(made);
	if (SUCCEEDED(status) && about.ddsCaps.dwCaps & DDSCAPS_FLIP)
		status = add_chain(made, about.dwBackBufferCount);
	if (SUCCEEDED(status)) {
		if (about.ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE)
			owner->primary = made;
		*out = surface_face(made, version);
	}
	drop_surface(made);
	return status;
}

/* Another surface of the same memory. */
HRESULT duplicate_surface(surface *from, int version, void **out)
{
	*out = NULL;
	if (from->about.ddsCaps.dwCaps & (DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX) || from->root != from)
		return DDERR_CANTDUPLICATE;
	surface *const made = new_surface(from->owner, &from->about, version);
	if (!made)
		return DDERR_OUTOFMEMORY;
	HRESULT status = share_pixels(&made->store, &from->store);
	if (SUCCEEDED(status)) {
		*out = surface_face(made, version);
	} else {
		keep_surface(made);
		drop_surface(made);
	}
	return status;
}

/* ---- the screen's mode ---- */

void lose_primary(draw *owner)
{
	if (!owner->primary)
		return;
	owner->primary->lost = TRUE;
	for (surface *at = owner->primary->back; at && at != owner->primary; at = at->back)
		at->lost = TRUE;
}

/* Gives a surface of the former mode the size and the format of the present one. */
HRESULT restore_surface(surface *self)
{
	DDSURFACEDESC2 mode;
	if (!self->lost)
		return DD_OK;
	current_mode(self->owner, &mode);
	if (mode.dwWidth != self->about.dwWidth || mode.dwHeight != self->about.dwHeight || mode.ddpfPixelFormat.dwRGBBitCount != self->about.ddpfPixelFormat.dwRGBBitCount)
		return DDERR_WRONGMODE;
	self->lost = FALSE;
	return DD_OK;
}

/* ---- lists ---- */

static BOOL alike(const DDSURFACEDESC2 *a, const DDSURFACEDESC2 *like)
{
	return (!(like->dwFlags & DDSD_WIDTH) || a->dwWidth == like->dwWidth) && (!(like->dwFlags & DDSD_HEIGHT) || a->dwHeight == like->dwHeight) &&
		(!(like->dwFlags & DDSD_CAPS) || (a->ddsCaps.dwCaps & like->ddsCaps.dwCaps) == like->ddsCaps.dwCaps) &&
		(!(like->dwFlags & DDSD_PIXELFORMAT) || same_format(&a->ddpfPixelFormat, &like->ddpfPixelFormat));
}

/* Hands a surface to a program's function, with a reference that is the program's from then on. */
HRESULT tell_surface(surface *what, int version, void *context, LPDDENUMSURFACESCALLBACK7 tell)
{
	DDSURFACEDESC2 wide = what->about;
	DDSURFACEDESC narrow = {0};
	if (version >= FACE_4)
		return tell(surface_face(what, version), &wide, context);
	narrow_description(&wide, &narrow);
	return tell(surface_face(what, version), (DDSURFACEDESC2 *)&narrow, context);
}

HRESULT each_surface(draw *owner, int version, DWORD flags, const DDSURFACEDESC2 *like, void *context, LPDDENUMSURFACESCALLBACK7 tell)
{
	surface *next;
	for (surface *at = owner->surfaces; at; at = next) {
		const BOOL match = flags & DDENUMSURFACES_ALL || (like && alike(&at->about, like) == !(flags & DDENUMSURFACES_NOMATCH));
		next = at->next;
		if (match && tell_surface(at, version, context, tell) == DDENUMRET_CANCEL)
			break;
	}
	return DD_OK;
}
