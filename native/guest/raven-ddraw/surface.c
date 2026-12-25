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
