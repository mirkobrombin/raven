/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The pictures of a film, drawn into DirectDraw surfaces. */
#include "amstream.h"
#include "../raven-quartz/frame.h"

typedef struct {
	channel channel;
	IDirectDrawMediaStream face;
	IDirectDraw *directdraw;
	/* What the program asked for; all of it zero before. */
	DDPIXELFORMAT format;
	LONG width, height;
	IDirectDrawPalette *palette;
	DWORD *image;
	SIZE_T room;
	/* The nearest entry of `shades` for each colour of 12 bits. */
	PALETTEENTRY shades[256];
	BYTE nearest[4096];
	BOOL matched;
} pictures;

typedef struct {
	sample sample;
	IDirectDrawSurface *surface;
	RECT part;
} picture_sample;

CHANNEL_FACE(pictures, IDirectDrawMediaStream, face)
SAMPLE_FACE(IDirectDrawStreamSample, shot)

static const DDPIXELFORMAT usual = {.dwSize = sizeof usual, .dwFlags = DDPF_RGB, .dwRGBBitCount = 32, .dwRBitMask = 0xff0000, .dwGBitMask = 0xff00,
	.dwBBitMask = 0xff};

/* ---- drawing ---- */

/* The colours of the surface, or those of the stream when it has none. */
static HRESULT match_palette(pictures *self, IDirectDrawSurface *surface)
{
	PALETTEENTRY shades[256];
	IDirectDrawPalette *palette = NULL;
	UINT colour, index;
	HRESULT status;
	if (FAILED(IDirectDrawSurface_GetPalette(surface, &palette)) || !palette) {
		if (!(palette = self->palette))
			return DDERR_NOPALETTEATTACHED;
		IDirectDrawPalette_AddRef(palette);
	}
	status = IDirectDrawPalette_GetEntries(palette, 0, 0, ARRAYSIZE(shades), shades);
	IDirectDrawPalette_Release(palette);
	if (FAILED(status) || (self->matched && !memcmp(shades, self->shades, sizeof shades)))
		return status;
	memcpy(self->shades, shades, sizeof shades);
	for (colour = 0; colour < ARRAYSIZE(self->nearest); ++colour) {
		const int red = (colour >> 8) * 17, green = (colour >> 4 & 15) * 17, blue = (colour & 15) * 17;
		int best = INT_MAX;
		for (index = 0; index < ARRAYSIZE(shades); ++index) {
			const int r = shades[index].peRed - red, g = shades[index].peGreen - green, b = shades[index].peBlue - blue;
			const int distance = r * r * 3 + g * g * 6 + b * b;
			if (distance < best) {
				best = distance;
				self->nearest[colour] = (BYTE)index;
			}
		}
	}
	self->matched = TRUE;
	return S_OK;
}

/* Puts the eight bits of a colour where the mask has them. */
static DWORD place(DWORD value, DWORD mask)
{
	DWORD low = mask & (0 - mask);
	return mask ? (DWORD)((ULONGLONG)value * (mask / low) / 255) * low : 0;
}

static void write_line(const pictures *self, const DDPIXELFORMAT *format, const DWORD *from, BYTE *to, LONG width)
{
	const DWORD bytes = format->dwRGBBitCount / 8;
	LONG x;
	if (format->dwFlags & DDPF_PALETTEINDEXED8) {
		for (x = 0; x < width; ++x)
			to[x] = self->nearest[(from[x] >> 12 & 0xf00) | (from[x] >> 8 & 0xf0) | (from[x] >> 4 & 0xf)];
		return;
	}
	if (bytes == 4 && format->dwRBitMask == usual.dwRBitMask && format->dwGBitMask == usual.dwGBitMask && format->dwBBitMask == usual.dwBBitMask) {
		memcpy(to, from, (SIZE_T)width * 4);
		return;
	}
	for (x = 0; x < width; ++x, to += bytes) {
		const DWORD value = place(from[x] >> 16 & 0xff, format->dwRBitMask) | place(from[x] >> 8 & 0xff, format->dwGBitMask) |
			place(from[x] & 0xff, format->dwBBitMask) | (format->dwFlags & DDPF_ALPHAPIXELS ? format->dwRGBAlphaBitMask : 0);
		memcpy(to, &value, bytes);
	}
}
