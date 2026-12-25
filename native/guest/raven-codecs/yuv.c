/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* msyuv.dll, iyuv_32.dll and tsbyuv.dll: pictures as light and two colours, two pixels to a colour, or squares of four or sixteen. */
#include "codec.h"

#if defined(CODEC_PACKED)
#define DEPTH 24
static BOOL reads(const BITMAPINFOHEADER *in)
{
	return in->biBitCount == 16 && (in->biCompression == mmioFOURCC('Y', 'U', 'Y', '2') || in->biCompression == mmioFOURCC('U', 'Y', 'V', 'Y') ||
		in->biCompression == mmioFOURCC('Y', 'V', 'Y', 'U'));
}
#elif defined(CODEC_PLANES)
#define DEPTH 24
static BOOL reads(const BITMAPINFOHEADER *in)
{
	return in->biBitCount == 12 && (in->biCompression == mmioFOURCC('I', 'Y', 'U', 'V') || in->biCompression == mmioFOURCC('I', '4', '2', '0'));
}
#else
#define DEPTH 16
static BOOL reads(const BITMAPINFOHEADER *in) { return in->biCompression == mmioFOURCC('Y', 'V', 'U', '9'); }
#endif

static BOOL draws(const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out)
{
	(void)in;
	return DEPTH == 16 ? out->biBitCount == 16 && out->biHeight > 0 : out->biBitCount == 8 || out->biBitCount == 16 || out->biBitCount == 24 || out->biBitCount == 32;
}
static WORD depth(const BITMAPINFOHEADER *in) { return (void)in, DEPTH; }

static int floored(int value, int by) { return value >= 0 ? value / by : -((by - 1 - value) / by); }

#if defined(CODEC_PACKED)
static void put(const canvas *to, LONG x, LONG y, int light, int u, int v)
{
	const LONG row = to->height - 1 - y;
	u -= 128, v -= 128;
	if (to->depth == 16) {
		/* Only the upper five bits count here, and the light keeps the range it has on television. */
		light = max(min(light & 0xf8, 235), 16), u &= ~7, v &= ~7;
		put_pixel(to, x, row, clip(light + floored(1371 * v, 1000)), clip(light + floored(-344 * u - 715 * v, 1024)), clip(light + floored(1732 * u, 1000)));
		return;
	}
	/* Each part of the sum is cut to a whole number by itself. */
	const int whole = (light - 16) * 1164 / 1000;
	/* The fourth byte of a pixel stays as it was. */
	BYTE *const unused = to->bits + (LONG_PTR)row * to->line + x * 4 + 3;
	const BYTE before = to->depth == 32 ? *unused : 0;
	put_pixel(to, x, row, clip(whole + v * 1596 / 1000), clip(whole - u * 391 / 1000 - v * 813 / 1000), clip(whole + u * 2018 / 1000));
	if (to->depth == 32)
		*unused = before;
}
#elif defined(CODEC_PLANES)
/* The colours move the light by whole steps first, and one scale with a start of its own for each part turns the sum into the part. */
static void put(const canvas *to, LONG x, LONG y, int light, int u, int v)
{
	light -= 16, u -= 128, v -= 128;
	const int red = light + floored(1596 * v + 1, 1164), blue = light + floored(2017 * u + 349, 1164);
	const int green = light + floored(5840 - 3910 * u, 11640) + floored(1120 - 8130 * v, 11640);
	put_pixel(to, x, to->height - 1 - y, clip(floored(1164 * red + 1074, 1000)), clip(floored(1164 * green + 968, 1000)), clip(floored(1164 * blue + 728, 1000)));
}
#else
/* Only the upper five bits of the light and of the colours count, and the parts are made with the bits the picture has room for. */
static void put(const canvas *to, LONG x, LONG y, int light, int u, int v)
{
	const int bits = to->green ? 6 : 5;
	light = (light & 0xf8) - 16, u = (u & 0xf8) - 128, v = (v & 0xf8) - 128;
	const int red = floored(116418 * light + 159701 * v - 5970, 800000), blue = floored(116364 * light + 201818 * u + 7273, 800000);
	const int green = floored(1192 * light - 402 * u - 833 * v - 100, 1024 << (8 - bits));
	put_pixel(to, x, to->height - 1 - y, max(min(red, 31), 0) << 3, max(min(green, (1 << bits) - 1), 0) << (8 - bits), max(min(blue, 31), 0) << 3);
}
#endif
