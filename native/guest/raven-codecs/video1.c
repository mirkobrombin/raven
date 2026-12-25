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

static LRESULT draw(instance *self, const BITMAPINFOHEADER *in, const BYTE *data, DWORD size, const canvas *to)
{
	const BYTE *const end = data + size;
	const WORD bits = in->biBitCount;
	DWORD skip = 0;
	(void)self;
	for (LONG top = 0; top < to->height; top += 4)
		for (LONG left = 0; left < to->width; left += 4) {
			WORD colours[8];
			int count = 1;
			if (skip) {
				--skip;
				continue;
			}
			if (end - data < 2)
				return ICERR_OK;
			const WORD mask = word_at(data);
			data += 2;
			if (mask >> 8 >= 0x84 && mask >> 8 < 0x88) {
				skip = mask - 0x8400;
				if (skip)
					--skip;
				/* One that leads beyond the picture ends in the last row of squares when there are 256 colours. */
				const DWORD across = (DWORD)(to->width + 3) / 4, next = (DWORD)(top * across + left) / 4 + skip + 1, last = ((DWORD)to->height - 1) / 4;
				if (bits == 8 && next > (last + 1) * across) {
					top = (LONG)last * 4, left = (LONG)(next % across) * 4 - 4;
					skip = 0;
				}
				continue;
			}
			if (bits == 8) {
				count = mask >> 8 < 0x80 ? 2 : mask >> 8 >= 0x88 ? 8 : 1;
				if (count > 1 && end - data < count)
					return ICERR_OK;
				for (int index = 0; index < count && count > 1; ++index)
					colours[index] = *data++;
				if (count == 1)
					colours[0] = mask & 0xff;
			} else {
				if (mask < 0x8000) {
					if (end - data < 4)
						return ICERR_OK;
					count = word_at(data) & 0x8000 ? 8 : 2;
					if (end - data < count * 2)
						return ICERR_OK;
					for (int index = 0; index < count; ++index, data += 2)
						colours[index] = word_at(data);
				} else
					colours[0] = mask & 0x7fff;
			}
			for (int pixel = 0; pixel < 16; ++pixel) {
				const int x = pixel & 3, y = pixel >> 2, second = !(mask >> pixel & 1);
				put(to, left + x, top + y, count == 1 ? colours[0] : count == 2 ? colours[second] : colours[(y & 2) << 1 | (x & 2) | second], bits);
			}
		}
	return ICERR_OK;
}

/* ---- making them ---- */

static BOOL takes(const BITMAPINFOHEADER *in) { return in->biBitCount == 8 || in->biBitCount == 16 || in->biBitCount == 24 || in->biBitCount == 32; }
static WORD packs(const BITMAPINFOHEADER *in) { return in->biBitCount == 8 ? 8 : 16; }
static DWORD most(LONG width, LONG height, WORD bits) { return (DWORD)(width / 4) * (height / 4) * (bits == 8 ? 10 : 18) + 2; }

typedef struct {
	BYTE red, green, blue;
	/* As the stream has it. */
	WORD code;
} colour;

static colour colour_at(const BITMAPINFOHEADER *in, const BYTE *bits, LONG x, LONG y)
{
	const BYTE *const at = bits + (LONG_PTR)y * pitch_of(in->biWidth, in->biBitCount) + x * in->biBitCount / 8;
	colour made;
	if (in->biBitCount == 8) {
		const DWORD count = in->biClrUsed && in->biClrUsed <= 256 ? in->biClrUsed : 256;
		const RGBQUAD *const colours = (const RGBQUAD *)((const BYTE *)in + in->biSize);
		made.code = *at;
		made.red = *at < count ? colours[*at].rgbRed : 0, made.green = *at < count ? colours[*at].rgbGreen : 0, made.blue = *at < count ? colours[*at].rgbBlue : 0;
	} else if (in->biBitCount == 16) {
		made.code = word_at(at) & 0x7fff;
		made.red = (BYTE)(made.code >> 10 << 3), made.green = (BYTE)(made.code >> 2 & 0xf8), made.blue = (BYTE)(made.code << 3);
	} else {
		made.red = at[2], made.green = at[1], made.blue = at[0];
		made.code = (WORD)(at[2] >> 3 << 10 | at[1] >> 3 << 5 | at[0] >> 3);
	}
	return made;
}

static int apart(const colour *left, const colour *right)
{
	const int red = left->red - right->red, green = left->green - right->green, blue = left->blue - right->blue;
	return red * red * 3 + green * green * 6 + blue * blue;
}
static int light(const colour *of) { return of->red * 3 + of->green * 6 + of->blue; }

/* Two of the pixels that stand for all of them best, the lighter first, and how far the farthest is from its own. */
static int pair(const colour *const *pixels, int count, const colour **first, const colour **second)
{
	const colour *low = pixels[0], *high = pixels[0];
	int worst = 0, middle;
	for (int index = 1; index < count; ++index) {
		if (light(pixels[index]) < light(low))
			low = pixels[index];
		if (light(pixels[index]) > light(high))
			high = pixels[index];
	}
	middle = (light(low) + light(high)) / 2;
	/* Of each half, the one nearest to its mean. */
	for (int half = 0; half < 2; ++half) {
		int red = 0, green = 0, blue = 0, members = 0, best = 0x7fffffff;
		for (int index = 0; index < count; ++index)
			if ((light(pixels[index]) > middle) == !half)
				red += pixels[index]->red, green += pixels[index]->green, blue += pixels[index]->blue, ++members;
		if (!members)
			continue;
		const colour mean = {(BYTE)(red / members), (BYTE)(green / members), (BYTE)(blue / members), 0};
		for (int index = 0; index < count; ++index)
			if (apart(pixels[index], &mean) < best) {
				best = apart(pixels[index], &mean);
				*(half ? &low : &high) = pixels[index];
			}
	}
	for (int index = 0; index < count; ++index)
		worst = max(worst, min(apart(pixels[index], low), apart(pixels[index], high)));
	*first = high;
	*second = low;
	return worst;
}

static BYTE *put_colour(BYTE *at, WORD code, WORD bits)
{
	*at++ = (BYTE)code;
	if (bits == 16)
		*at++ = (BYTE)(code >> 8);
	return at;
}

static BYTE *put_skip(BYTE *at, DWORD *count)
{
	for (; *count; at += 2) {
		const DWORD part = min(*count, 0x3ff);
		at[0] = (BYTE)part, at[1] = (BYTE)(0x84 | part >> 8);
		*count -= part;
	}
	return at;
}
