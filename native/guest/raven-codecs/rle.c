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

static DWORD pack(instance *self, const BITMAPINFOHEADER *in, const BYTE *bits, const BYTE *before, WORD bits_out, BYTE *out)
{
	const LONG pitch = pitch_of(in->biWidth, 8), width = in->biWidth;
	BYTE *at = out;
	LONG below = 0;
	(void)self, (void)bits_out;
	for (LONG y = 0; y < in->biHeight; ++y) {
		const BYTE *const now = bits + (LONG_PTR)y * pitch, *const old = before ? before + (LONG_PTR)y * pitch : NULL;
		LONG x = 0;
		if (kept(now, old, 0, width) == width) {
			++below;
			continue;
		}
		for (; below > 0; below -= min(below, 255), at += 4)
			at[0] = 0, at[1] = 2, at[2] = 0, at[3] = (BYTE)min(below, 255);
		while (x < width) {
			LONG same = kept(now, old, x, width);
			if (x + same == width)
				break;
			if (same > 4) {
				for (x += same; same > 0; same -= min(same, 255), at += 4)
					at[0] = 0, at[1] = 2, at[2] = (BYTE)min(same, 255), at[3] = 0;
				continue;
			}
			LONG count = run_at(now, x, width);
			if (count < 4) {
				/* Different ones, until a run or what stays is worth a word of its own. */
				count = 0;
				while (x + count < width && count < 255 && run_at(now, x + count, width) < 4 && kept(now, old, x + count, width) <= 4)
					++count;
			}
			if (count >= 3 && run_at(now, x, width) < count) {
				at[0] = 0, at[1] = (BYTE)count;
				memcpy(at + 2, now + x, count);
				if (count & 1)
					at[2 + count] = 0;
				at += 2 + ((count + 1) & ~1);
				x += count;
				continue;
			}
			count = run_at(now, x, width);
			*at++ = (BYTE)count;
			*at++ = now[x];
			x += count;
		}
		*at++ = 0, *at++ = 0;
	}
	*at++ = 0, *at++ = 1;
	return (DWORD)(at - out);
}

const codec this_codec = {mmioFOURCC('M', 'R', 'L', 'E'), VIDCF_QUALITY | VIDCF_CRUNCH | VIDCF_TEMPORAL, 0x104, L"MS-RLE", L"Microsoft RLE", 8500, 15, reads, draws, depth, 1, FALSE, NULL,
	draw, takes, depth, BI_RLE8, most, pack};
