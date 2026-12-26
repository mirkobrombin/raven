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

static void send_level(image *to, surface *level, int side, int number, const palette *colors, const DDCOLORKEY *key)
{
	const picture from = pixels_of(level);
	const texels made_of = texels_of(from.format);
	if (made_of != TEXELS_COLOR) {
		image_upload(to, side, number, from.bits, from.pitch, made_of == TEXELS_BUMP ? from.height : (from.height + 3) / 4);
		return;
	}
	const int pitch = from.width * (int)sizeof(DWORD);
	DWORD *const wide = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)pitch * from.height);
	if (!wide)
		return;
	widen_pixels(&from, colors, key, wide, pitch);
	image_upload(to, side, number, wide, pitch, from.height);
	release(wide);
}

/* The card's texture of a surface and what is made with it. With a key, the texels in it are seen through. */
image *texture_of(surface *top, BOOL keyed)
{
	const DWORD caps = top->about.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP;
	const palette *const colors = top->colors ? top->colors : top->owner->primary ? top->owner->primary->colors : NULL;
	const DDCOLORKEY *const key = keyed && top->about.dwFlags & DDSD_CKSRCBLT ? &top->about.ddckCKSrcBlt : NULL;
	const BOOL numbers = (top->about.ddpfPixelFormat.dwFlags & DDPF_PALETTEINDEXED8) != 0;
	surface *sides[6] = {top};
	int count = 1, levels = 1;
	if (top->emptied || !open_card(top->owner))
		return NULL;
	/* What Direct3D has drawn on is read where it lies. */
	if (top->store.ahead && !key)
		return top->store.target;
	fetch(top);
	for (surface *at = next_level(top); at; at = next_level(at))
		++levels;
	if (caps)
		for (const attachment *at = top->attached; at && count < 6; at = at->next)
			if (at->what->side)
				sides[at->what->side] = at->what, ++count;
	if (!top->texture) {
		top->texture = image_make(top->owner->card, IMAGE_TEXTURE, texels_of(&top->about.ddpfPixelFormat), top->about.dwWidth, top->about.dwHeight, levels, caps != 0);
		if (!top->texture)
			return NULL;
		top->shown_key = !key;
	}
	const BOOL all = top->shown_key != (key != NULL) || (key && memcmp(key, &top->sent_key, sizeof *key)) || (numbers && (top->sent_palette != colors || (colors && top->sent_change != colors->changes)));
	for (int side = 0; side < 6; ++side) {
		int number = 0;
		for (surface *level = sides[side]; level && number < levels; level = next_level(level), ++number)
			if (all || level->texels_sent != level->store.written + 1) {
				send_level(top->texture, level, side, number, colors, key);
				level->texels_sent = level->store.written + 1;
			}
	}
	top->shown_key = key != NULL;
	if (key)
		top->sent_key = *key;
	top->sent_palette = colors;
	top->sent_change = colors ? colors->changes : 0;
	return top->texture;
}

/* ---- copies on the card ---- */

BOOL copy_on_card(surface *to, const RECT *target, const RECT *part, surface *from, const RECT *source, const copy_rule *rule)
{
	const BOOL keyed = rule->by_source;
	const float width = from->about.dwWidth, height = from->about.dwHeight;
	if (keyed && memcmp(&rule->source, &from->about.ddckCKSrcBlt, sizeof rule->source))
		return FALSE;
	image *const texture = texture_of(from, keyed), *const on = texture ? target_of(to, FALSE) : NULL;
	const float corners[4] = {(rule->mirror ? source->right : source->left) / width, (rule->flip ? source->bottom : source->top) / height, (rule->mirror ? source->left : source->right) / width,
		(rule->flip ? source->top : source->bottom) / height};
	if (!on || on == texture || !image_copy(on, target, part, texture, corners, keyed, FALSE))
		return FALSE;
	drawn(to);
	return TRUE;
}

void forget_card(surface *what)
{
	image_drop(what->texture);
	what->texture = NULL;
	image_drop(what->store.target);
	what->store.target = NULL;
	what->store.ahead = FALSE;
}
