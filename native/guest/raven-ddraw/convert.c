/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Pixels of any format as the 32-bit colours the card has, and back. */
#include "directdraw.h"

/* One colour of a pixel: where its bits lie, and what each of their values is out of 255. */
typedef struct {
	DWORD mask;
	int shift, bits;
	BYTE scale[256];
} channel;

static void set_channel(channel *out, DWORD mask)
{
	out->mask = mask;
	out->shift = out->bits = 0;
	if (!mask)
		return;
	while (!(mask >> out->shift & 1))
		++out->shift;
	while (out->shift + out->bits < 32 && mask >> (out->shift + out->bits) & 1)
		++out->bits;
	if (out->bits > 8) {
		out->shift += out->bits - 8;
		out->bits = 8;
	}
	const int most = (1 << out->bits) - 1;
	for (int at = 0; at <= most; ++at)
		out->scale[at] = (BYTE)((at * 255 + most / 2) / most);
}
static BYTE get(const channel *from, DWORD value) { return from->scale[(value & from->mask) >> from->shift & 255]; }
static DWORD put(const channel *to, DWORD value) { return to->bits ? (value >> (8 - to->bits) << to->shift) & to->mask : 0; }

typedef struct {
	channel red, green, blue, alpha;
	BOOL gray, only_alpha;
} layout;

static void read_layout(const DDPIXELFORMAT *format, layout *out)
{
	const BOOL alpha = format->dwFlags & DDPF_ALPHAPIXELS && format->dwRGBAlphaBitMask;
	memset(out, 0, sizeof *out);
	out->gray = (format->dwFlags & DDPF_LUMINANCE) != 0;
	out->only_alpha = (format->dwFlags & DDPF_ALPHA) != 0;
	if (out->only_alpha) {
		set_channel(&out->alpha, format->dwRGBBitCount == 16 ? 0xffff : 0xff);
		return;
	}
	set_channel(&out->red, format->dwRBitMask);
	if (!out->gray) {
		set_channel(&out->green, format->dwGBitMask);
		set_channel(&out->blue, format->dwBBitMask);
	}
	if (alpha)
		set_channel(&out->alpha, format->dwRGBAlphaBitMask);
}

static DWORD widen(const layout *with, DWORD value)
{
	const DWORD alpha = with->alpha.bits ? get(&with->alpha, value) : 255;
	if (with->only_alpha)
		return alpha << 24;
	const DWORD red = get(&with->red, value);
	return with->gray ? alpha << 24 | red * 0x10101 : alpha << 24 | red << 16 | (DWORD)get(&with->green, value) << 8 | get(&with->blue, value);
}

static DWORD load(const BYTE *at, int bytes) { return bytes == 1 ? *at : bytes == 2 ? *(const WORD *)at : bytes == 3 ? *(const WORD *)at | (DWORD)at[2] << 16 : *(const DWORD *)at; }

DWORD wide_color(const DDPIXELFORMAT *format, const palette *colors, DWORD value)
{
	layout with;
	if (format->dwFlags & DDPF_PALETTEINDEXED8) {
		const PALETTEENTRY entry = colors ? colors->entries[value & 255] : (PALETTEENTRY){0};
		return 0xff000000 | (DWORD)entry.peRed << 16 | (DWORD)entry.peGreen << 8 | entry.peBlue;
	}
	read_layout(format, &with);
	return widen(&with, value);
}
