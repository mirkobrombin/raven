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

/* The parts of the target that the copy may touch, one rectangle at a time. */
static HRESULT each_part(surface *to, const RECT *target, BOOL clipped, void (*draw_part)(const RECT *part, void *context), void *context)
{
	const RECT all = {0, 0, to->about.dwWidth, to->about.dwHeight};
	RECT whole_part;
	if (!IntersectRect(&whole_part, target, &all))
		return DD_OK;
	if (!clipped || !to->clip) {
		draw_part(&whole_part, context);
		return DD_OK;
	}
	RGNDATA *const list = clipper_list(to->clip, &whole_part);
	if (!list)
		return DDERR_NOCLIPLIST;
	for (DWORD at = 0; at < list->rdh.nCount; ++at)
		draw_part((const RECT *)list->Buffer + at, context);
	release(list);
	return DD_OK;
}

static BOOL covers(const surface *self, const RECT *part) { return !part->left && !part->top && part->right == (LONG)self->about.dwWidth && part->bottom == (LONG)self->about.dwHeight; }

typedef struct {
	/* The surfaces, when the card copies. */
	surface *on, *with;
	BOOL failed, listed;
	picture to, from;
	const RECT *target, *source;
	const copy_rule *rule;
	DWORD value, mask;
} work;

static int nearest(int at, int from, int to) { return (int)((2 * (LONGLONG)at * from + to) / (2 * (LONGLONG)to)); }
static void copy_part(const RECT *part, void *context)
{
	work *const now = context;
	const RECT *target = now->target, *source = now->source;
	const int wide = target->right - target->left, high = target->bottom - target->top, from_wide = source->right - source->left, from_high = source->bottom - source->top;
	RECT taken;
	/* Each part of a clipper's list is stretched by itself, from whole pixels. */
	if (now->listed && (wide != from_wide || high != from_high)) {
		taken = (RECT){nearest(part->left - target->left, from_wide, wide), nearest(part->top - target->top, from_high, high), nearest(part->right - target->left, from_wide, wide), nearest(part->bottom - target->top, from_high, high)};
		if (now->rule->mirror)
			SetRect(&taken, from_wide - taken.right, taken.top, from_wide - taken.left, taken.bottom);
		if (now->rule->flip)
			SetRect(&taken, taken.left, from_high - taken.bottom, taken.right, from_high - taken.top);
		OffsetRect(&taken, source->left, source->top);
		if (IsRectEmpty(&taken))
			return;
		target = part;
		source = &taken;
	}
	if (now->on)
		now->failed |= !copy_on_card(now->on, target, part, now->with, source, now->rule);
	else
		copy_pixels(&now->to, target, &now->from, source, part, now->rule);
}
static void fill_part(const RECT *part, void *context)
{
	work *const now = context;
	if (now->on) {
		now->failed |= !image_fill(now->on->store.target, part, now->value);
		return;
	}
	fill_pixels(&now->to, part, now->value, now->mask);
}

static HRESULT ready(const surface *self)
{
	return self->emptied || self->lost ? DDERR_SURFACELOST : self->dc || self->locked_count ? DDERR_SURFACEBUSY : DD_OK;
}

static HRESULT changed(surface *to, const RECT *target, HRESULT status)
{
	if (SUCCEEDED(status)) {
		++to->changes;
		if (!to->store.ahead)
			++to->store.written;
		show_surface(to, target);
	}
	return status;
}
