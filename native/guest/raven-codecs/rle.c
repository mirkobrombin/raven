/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* msrle32.dll: pictures of 256 colours whose runs are counted, as the bitmaps of Windows have them. */
#include "codec.h"

static BOOL reads(const BITMAPINFOHEADER *in)
{
	return in->biBitCount == 8 && (in->biCompression == BI_RLE8 || in->biCompression == BI_RGB || in->biCompression == mmioFOURCC('m', 'r', 'l', 'e') ||
		in->biCompression == mmioFOURCC('M', 'R', 'L', 'E'));
}
static BOOL draws(const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out) { return (void)in, out->biBitCount == 8 && out->biHeight > 0; }
static WORD depth(const BITMAPINFOHEADER *in) { return (void)in, 8; }

static LRESULT draw(instance *self, const BITMAPINFOHEADER *in, const BYTE *data, DWORD size, const canvas *to)
{
	const BYTE *const end = data + size;
	LONG x = 0, y = 0;
	(void)self;
	if (in->biCompression == BI_RGB) {
		for (; y < to->height && end - data >= to->line; ++y, data += to->line)
			memcpy(to->bits + (LONG_PTR)y * to->line, data, to->width);
		return ICERR_OK;
	}
	while (end - data >= 2) {
		const BYTE count = data[0], value = data[1];
		data += 2;
		if (count) {
			if (y < to->height && x < to->width)
				memset(to->bits + (LONG_PTR)y * to->line + x, value, min(count, to->width - x));
			x += count;
		} else if (!value) {
			x = 0;
			++y;
		} else if (value == 1) {
			break;
		} else if (value == 2) {
			if (end - data < 2)
				break;
			x += data[0];
			y += data[1];
			data += 2;
		} else {
			/* So many pixels as they are, filled up to an even number of bytes. */
			if (end - data < value)
				break;
			if (y < to->height && x < to->width)
				memcpy(to->bits + (LONG_PTR)y * to->line + x, data, min(value, to->width - x));
			x += value;
			data += min(end - data, (value + 1) & ~1);
		}
	}
	return ICERR_OK;
}

/* ---- making them ---- */

static BOOL takes(const BITMAPINFOHEADER *in) { return in->biBitCount == 8; }
static DWORD most(LONG width, LONG height, WORD bits) { return (void)bits, (DWORD)(width * 2 + 4) * height + 2; }

/* The pixels from `at` on that stay as they were. */
static LONG kept(const BYTE *now, const BYTE *before, LONG at, LONG width)
{
	LONG count = 0;
	while (before && at + count < width && now[at + count] == before[at + count])
		++count;
	return count;
}

static LONG run_at(const BYTE *now, LONG at, LONG width)
{
	LONG count = 1;
	while (at + count < width && count < 255 && now[at + count] == now[at])
		++count;
	return count;
}
