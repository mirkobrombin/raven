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

static DWORD pack(instance *self, const BITMAPINFOHEADER *in, const BYTE *bits, const BYTE *before, WORD depth, BYTE *out)
{
	/* What the eye is asked to forgive: none of it at the highest quality. */
	const int lost = (int)(10000 - min(self->quality, 10000)) / 50, slack = lost * lost / 4 * 10;
	BYTE *at = out;
	DWORD kept = 0;
	for (LONG top = 0; top + 4 <= in->biHeight; top += 4)
		for (LONG left = 0; left + 4 <= in->biWidth; left += 4) {
			colour pixels[16];
			const colour *all[16], *first, *second;
			int moved = 0, worst;
			for (int index = 0; index < 16; ++index) {
				pixels[index] = colour_at(in, bits, left + (index & 3), top + (index >> 2));
				all[index] = &pixels[index];
				if (before) {
					const colour old = colour_at(in, before, left + (index & 3), top + (index >> 2));
					moved = max(moved, apart(&old, &pixels[index]) + (!slack && old.code != pixels[index].code));
				}
			}
			if (before && moved <= slack) {
				++kept;
				continue;
			}
			at = put_skip(at, &kept);
			worst = pair(all, 16, &first, &second);
			if (apart(first, second) <= slack && (slack || first->code == second->code)) {
				/* The colour that says to leave squares alone cannot be said: the next one is. */
				WORD code = (WORD)(0x8000 | first->code);
				if (code >= 0x8400 && code < 0x8800)
					code = (WORD)((code & 0x3ff) | (code & 0x200 ? 0x8800 : 0x8000));
				*at++ = (BYTE)code, *at++ = (BYTE)(code >> 8);
				continue;
			}
			WORD mask = 0;
			if (worst <= slack) {
				for (int index = 0; index < 16; ++index)
					if (apart(all[index], first) < apart(all[index], second))
						mask |= (WORD)(1 << index);
				/* The last pixel is never of the first colour: the top bit has another meaning. */
				if (mask & 0x8000) {
					const colour *const other = first;
					first = second, second = other, mask = (WORD)~mask;
				}
				*at++ = (BYTE)mask, *at++ = (BYTE)(mask >> 8);
				at = put_colour(put_colour(at, first->code, depth), second->code, depth);
				continue;
			}
			const colour *chosen[8];
			for (int quarter = 0; quarter < 4; ++quarter) {
				static const BYTE places[4] = {0, 1, 4, 5};
				const int start = (quarter & 1) * 2 + (quarter >> 1) * 8;
				const colour *part[4];
				for (int index = 0; index < 4; ++index)
					part[index] = all[start + places[index]];
				pair(part, 4, &chosen[quarter * 2], &chosen[quarter * 2 + 1]);
				for (int index = 0; index < 4; ++index)
					if (apart(part[index], chosen[quarter * 2]) < apart(part[index], chosen[quarter * 2 + 1]))
						mask |= (WORD)(1 << (start + places[index]));
			}
			/* With indexes the top of the mask says that there are eight, and 16 bits have a bit in the first colour for it. */
			const BOOL top_set = mask >> 15;
			if (top_set != (depth == 8)) {
				const colour *const other = chosen[6];
				chosen[6] = chosen[7], chosen[7] = other;
				mask ^= 0xcc00;
			}
			if (depth == 8 && mask < 0x9000) {
				const colour *const other = chosen[4];
				chosen[4] = chosen[5], chosen[5] = other;
				mask ^= 0x3300;
			}
			*at++ = (BYTE)mask, *at++ = (BYTE)(mask >> 8);
			for (int index = 0; index < 8; ++index)
				at = put_colour(at, (WORD)(chosen[index]->code | (depth == 16 && !index ? 0x8000 : 0)), depth);
		}
	at = put_skip(at, &kept);
	*at++ = 0, *at++ = 0;
	return (DWORD)(at - out);
}

const codec this_codec = {mmioFOURCC('M', 'S', 'V', 'C'), VIDCF_QUALITY | VIDCF_TEMPORAL, 0x10000, L"MS-CRAM", L"Microsoft Video 1", 7500, 15, reads, draws, depth, 4, TRUE, NULL, draw, takes,
	packs, mmioFOURCC('C', 'R', 'A', 'M'), most, pack};
