/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* msvidc32.dll, Video 1: squares of four by four pixels, each left as it was, of one colour, of two, or with two in each of its quarters. */
#include "codec.h"

static BOOL reads(const BITMAPINFOHEADER *in)
{
	switch (in->biCompression) {
	case mmioFOURCC('C', 'R', 'A', 'M'):
	case mmioFOURCC('M', 'S', 'V', 'C'):
	case mmioFOURCC('W', 'H', 'A', 'M'):
	case mmioFOURCC('m', 's', 'v', 'c'):
	case mmioFOURCC('c', 'r', 'a', 'm'):
		return in->biBitCount == 8 || in->biBitCount == 16;
	}
	return FALSE;
}
static BOOL draws(const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out)
{
	return out->biBitCount == 8 || (in->biBitCount == 16 && (out->biBitCount == 16 || out->biBitCount == 24));
}
static WORD depth(const BITMAPINFOHEADER *in) { return in->biBitCount; }

/* The colour of a pixel: an index, or five bits of each. */
static void put(const canvas *to, LONG x, LONG y, WORD colour, WORD bits)
{
	if (bits == 16) {
		const int red = colour >> 10 & 31, green = colour >> 5 & 31, blue = colour & 31;
		if (to->depth == 16 && !to->green)
			memcpy(to->bits + (LONG_PTR)y * to->line + x * 2, &colour, 2);
		else
			put_pixel(to, x, y, red << 3, green << 3, blue << 3);
	} else if (to->twice) {
		for (int each = 0; each < 4; ++each)
			(to->bits + (LONG_PTR)(y * 2 + (each >> 1)) * to->line)[x * 2 + (each & 1)] = (BYTE)colour;
	} else
		(to->bits + (LONG_PTR)y * to->line)[x] = (BYTE)colour;
}

static WORD word_at(const BYTE *data) { return (WORD)(data[0] | data[1] << 8); }
