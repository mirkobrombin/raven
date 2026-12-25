/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Drawing on surfaces: the lock that hands out their pixels, and the copies between them. */
#include "directdraw.h"

static picture picture_of(const surface *from) { return (picture){from->store.bits, from->store.pitch, from->about.dwWidth, from->about.dwHeight, &from->about.ddpfPixelFormat}; }

static BOOL inside(const surface *self, const RECT *part)
{
	return part->left >= 0 && part->top >= 0 && part->left < part->right && part->top < part->bottom && part->right <= (LONG)self->about.dwWidth && part->bottom <= (LONG)self->about.dwHeight;
}

/* ---- locks ---- */

static BYTE *address(const surface *self, const RECT *part)
{
	const int block = block_bytes(&self->about.ddpfPixelFormat);
	return block ? self->store.bits + part->top / 4 * self->store.pitch + part->left / 4 * block : self->store.bits + part->top * self->store.pitch + part->left * format_bits(&self->about.ddpfPixelFormat) / 8;
}

HRESULT lock_surface(surface *self, const RECT *part, int version, DDSURFACEDESC2 *out, DWORD flags)
{
	const RECT all = {0, 0, self->about.dwWidth, self->about.dwHeight};
	RECT both;
	if (!out || (out->dwSize != sizeof(DDSURFACEDESC) && out->dwSize != sizeof(DDSURFACEDESC2)) || (part && (part->left < 0 || part->top < 0 || part->left > part->right || part->top > part->bottom || part->right > all.right || part->bottom > all.bottom)))
		return DDERR_INVALIDPARAMS;
	if (self->lost || self->emptied)
		return DDERR_SURFACELOST;
	if (self->dc || self->locked_count == LOCKS || (!part && self->locked_count))
		return DDERR_SURFACEBUSY;
	if (!part)
		part = &all;
	for (int at = 0; at < self->locked_count; ++at)
		if (IntersectRect(&both, &self->locked[at], part))
			return DDERR_SURFACEBUSY;
	fetch(self);
	self->locked[self->locked_count] = *part;
	self->read_only[self->locked_count++] = (flags & DDLOCK_READONLY) != 0;
	DDSURFACEDESC2 about = self->about;
	about.lpSurface = address(self, part);
	if (out->dwSize == sizeof(DDSURFACEDESC2))
		*out = about;
	else
		narrow_description(&about, (DDSURFACEDESC *)out);
	return DD_OK;
}

/* The versions before the fourth name a lock by its first pixel, the later ones by its rectangle; nothing names the one there is. */
HRESULT unlock_surface(surface *self, const void *what, int version)
{
	const RECT all = {0, 0, self->about.dwWidth, self->about.dwHeight};
	int at = 0;
	if (!self->locked_count)
		return self->dc && version >= FACE_4 ? DDERR_INVALIDRECT : DDERR_NOTLOCKED;
	if (version >= FACE_4) {
		const RECT *const part = what ? what : &all;
		while (at < self->locked_count && !EqualRect(&self->locked[at], part))
			++at;
	} else if (what && self->locked_count > 1) {
		while (at < self->locked_count && address(self, &self->locked[at]) != what)
			++at;
	}
	if (at == self->locked_count)
		return DDERR_INVALIDRECT;
	const RECT part = self->locked[at];
	const BOOL only_read = self->read_only[at];
	self->locked[at] = self->locked[--self->locked_count];
	self->read_only[at] = self->read_only[self->locked_count];
	if (!only_read) {
		++self->store.written;
		++self->changes;
		show_surface(self, &part);
	}
	return DD_OK;
}

/* ---- copies ---- */
