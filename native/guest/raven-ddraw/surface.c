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
