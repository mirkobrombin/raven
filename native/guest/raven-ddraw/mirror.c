/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The copies of surfaces that lie on the card. Direct3D draws on them and reads textures from them; the pixels in memory are brought up to
 * date when a program looks at them, and the card's when the program has written. */
#include "directdraw.h"

card *open_card(draw *owner)
{
	if (!owner->card)
		owner->card = card_open(owner->window);
	return owner->card;
}

static picture pixels_of(const surface *from) { return (picture){from->store.bits, from->store.pitch, from->about.dwWidth, from->about.dwHeight, &from->about.ddpfPixelFormat}; }
static BOOL deep(const surface *what) { return (what->about.ddpfPixelFormat.dwFlags & DDPF_ZBUFFER) != 0; }

/* Whether the card can have a surface as something to draw on: colours that are not numbers or blocks. */
BOOL drawn_on_card(const surface *what)
{
	return !what->emptied && !(what->about.ddpfPixelFormat.dwFlags & (DDPF_FOURCC | DDPF_PALETTEINDEXED8 | DDPF_LUMINANCE | DDPF_ALPHA | DDPF_BUMPDUDV)) && what->about.dwWidth <= 16384 && what->about.dwHeight <= 16384;
}

/* The card's copy of a surface to draw on, with the present pixels unless they are all about to be drawn over. */
image *target_of(surface *what, BOOL fresh)
{
	pixels *const store = &what->store;
	const int width = what->about.dwWidth, height = what->about.dwHeight;
	if (!drawn_on_card(what) || !open_card(what->owner))
		return NULL;
	if (!store->target) {
		const DDPIXELFORMAT *const format = &what->about.ddpfPixelFormat;
		store->target = image_make(what->owner->card, !deep(what) ? IMAGE_TARGET : format->dwFlags & DDPF_STENCILBUFFER ? IMAGE_STENCIL : IMAGE_DEPTH, TEXELS_COLOR, width, height, 1, FALSE);
		store->sent = store->written - 1;
	}
	if (!store->target || deep(what) || store->ahead || store->sent == store->written || fresh)
		return store->target;
	DWORD *const wide = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)width * height * sizeof *wide);
	if (wide) {
		const picture from = pixels_of(what);
		widen_pixels(&from, NULL, NULL, wide, width * sizeof *wide);
		image_upload(store->target, 0, 0, wide, width * sizeof *wide, height);
		store->sent = store->written;
		release(wide);
	}
	return store->target;
}

/* The card has drawn on it: its pixels are the newer ones. */
void drawn(surface *what)
{
	if (!deep(what))
		what->store.ahead = TRUE;
	++what->changes;
}

/* Brings the pixels in memory up to date. */
void fetch(surface *what)
{
	pixels *const store = &what->store;
	const int width = what->about.dwWidth, height = what->about.dwHeight;
	if (!store->ahead)
		return;
	store->ahead = FALSE;
	DWORD *const wide = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)width * height * sizeof *wide);
	if (wide && image_download(store->target, wide, width * sizeof *wide)) {
		const picture to = pixels_of(what);
		narrow_pixels(wide, width * sizeof *wide, &to);
		store->sent = store->written;
	}
	release(wide);
}

/* ---- textures ---- */

static texels texels_of(const DDPIXELFORMAT *format)
{
	if (format->dwFlags & DDPF_FOURCC)
		return TEXELS_DXT1 + (format->dwFourCC >> 24) - '1';
	return format->dwFlags & DDPF_BUMPDUDV && format->dwRGBBitCount == 16 && !(format->dwFlags & DDPF_BUMPLUMINANCE) ? TEXELS_BUMP : TEXELS_COLOR;
}

/* The next smaller picture of a texture, among what hangs on it. */
surface *next_level(const surface *level)
{
	for (const attachment *at = level->attached; at; at = at->next)
		if (at->what->about.ddsCaps.dwCaps & DDSCAPS_MIPMAP && !at->what->side)
			return at->what;
	return NULL;
}
