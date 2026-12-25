/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven's codecs of Video for Windows: the messages of the codec manager. */
#include "codec.h"

/* ---- colours ---- */

/* Six steps of each colour, and the greys between them. */
void shared_colours(RGBQUAD *out)
{
	memset(out, 0, 256 * sizeof *out);
	for (int index = 0; index < 216; ++index) {
		out[index].rgbRed = (BYTE)(index / 36 * 51);
		out[index].rgbGreen = (BYTE)(index / 6 % 6 * 51);
		out[index].rgbBlue = (BYTE)(index % 6 * 51);
	}
	for (int index = 216; index < 256; ++index)
		out[index].rgbRed = out[index].rgbGreen = out[index].rgbBlue = (BYTE)((index - 215) * 255 / 41);
}

static BYTE nearest(LONG x, LONG y, int red, int green, int blue)
{
	static const BYTE places[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
	const int more = places[y & 3][x & 3] * 51 / 16;
	return (BYTE)((red + more) / 51 * 36 + (green + more) / 51 * 6 + (blue + more) / 51);
}

void put_pixel(const canvas *to, LONG x, LONG y, int red, int green, int blue)
{
	BYTE *const line = to->bits + (LONG_PTR)y * to->line;
	switch (to->depth) {
	case 8:
		if (to->twice) {
			for (int each = 0; each < 4; ++each)
				(to->bits + (LONG_PTR)(y * 2 + (each >> 1)) * to->line)[x * 2 + (each & 1)] = nearest(x * 2 + (each & 1), y * 2 + (each >> 1), red, green, blue);
			break;
		}
		line[x] = nearest(x, y, red, green, blue);
		break;
	case 16: {
		const WORD made = to->green ? (WORD)(red >> 3 << 11 | green >> 2 << 5 | blue >> 3) : (WORD)(red >> 3 << 10 | green >> 3 << 5 | blue >> 3);
		memcpy(line + x * 2, &made, 2);
		break;
	}
	case 24:
		line[x * 3] = (BYTE)blue, line[x * 3 + 1] = (BYTE)green, line[x * 3 + 2] = (BYTE)red;
		break;
	case 32:
		line[x * 4] = (BYTE)blue, line[x * 4 + 1] = (BYTE)green, line[x * 4 + 2] = (BYTE)red, line[x * 4 + 3] = 0;
		break;
	}
}

/* ---- formats ---- */

static LONG cut(const codec *kind, LONG side) { return kind->block > 1 ? side / kind->block * kind->block : side; }

static BOOL plain(const BITMAPINFOHEADER *format)
{
	if (format->biCompression == BI_RGB)
		return TRUE;
	const DWORD *const masks = (const DWORD *)(format + 1);
	return format->biCompression == BI_BITFIELDS && format->biBitCount == 16 && masks[0] == 0xf800 && masks[1] == 0x7e0 && masks[2] == 0x1f;
}

static LRESULT decompress_query(const codec *kind, const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out)
{
	if (!in || !kind->reads(in))
		return ICERR_BADFORMAT;
	if (!out)
		return ICERR_OK;
	const LONG width = cut(kind, in->biWidth), height = cut(kind, magnitude(in->biHeight));
	const BOOL same = out->biWidth == width && magnitude(out->biHeight) == height, twice = out->biWidth == width * 2 && magnitude(out->biHeight) == height * 2;
	if (kind->doubles && kind->block > 1 && !same && !twice)
		return ICERR_BADSIZE;
	if (!plain(out) || !kind->draws(in, out))
		return ICERR_BADFORMAT;
	return same || (twice && kind->doubles && out->biBitCount == 8) ? ICERR_OK : ICERR_BADFORMAT;
}

static DWORD colour_count(const BITMAPINFOHEADER *format)
{
	return format->biBitCount > 8 ? 0 : format->biClrUsed && format->biClrUsed <= 256 ? format->biClrUsed : 1u << format->biBitCount;
}
