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

static LRESULT decompress_format(const codec *kind, const BITMAPINFOHEADER *in, BITMAPINFOHEADER *out)
{
	if (!in || !kind->reads(in))
		return ICERR_BADFORMAT;
	const WORD depth = kind->depth(in);
	if (!out)
		return (LRESULT)(sizeof *out + (depth == 8 ? 256 * sizeof(RGBQUAD) : 0));
	memset(out, 0, sizeof *out);
	out->biSize = sizeof *out;
	out->biWidth = cut(kind, in->biWidth);
	out->biHeight = cut(kind, magnitude(in->biHeight));
	out->biPlanes = 1;
	out->biBitCount = depth;
	out->biSizeImage = (DWORD)(pitch_of(out->biWidth, depth) * out->biHeight);
	if (depth == 8 && in->biBitCount <= 8) {
		memset(out + 1, 0, 256 * sizeof(RGBQUAD));
		memcpy(out + 1, (const BYTE *)in + in->biSize, colour_count(in) * sizeof(RGBQUAD));
	}
	return ICERR_OK;
}

static LRESULT decompress_palette(const codec *kind, const BITMAPINFOHEADER *in, BITMAPINFOHEADER *out)
{
	if (!in || !kind->reads(in))
		return ICERR_BADFORMAT;
	if (!out)
		return (LRESULT)(sizeof *out + 256 * sizeof(RGBQUAD));
	if (in->biBitCount <= 8) {
		memset(out + 1, 0, 256 * sizeof(RGBQUAD));
		memcpy(out + 1, (const BYTE *)in + in->biSize, colour_count(in) * sizeof(RGBQUAD));
	} else
		shared_colours((RGBQUAD *)(out + 1));
	out->biClrUsed = 256;
	out->biClrImportant = 0;
	return ICERR_OK;
}

static LRESULT decompress(instance *self, const ICDECOMPRESS *about)
{
	const BITMAPINFOHEADER *const in = about->lpbiInput, *const out = about->lpbiOutput;
	const LRESULT fits = decompress_query(self->kind, in, out);
	if (fits)
		return fits;
	/* A picture that is the one before has nothing in it. */
	if (!in->biSizeImage || about->dwFlags & ICDECOMPRESS_NULLFRAME)
		return ICERR_OK;
	const LONG pitch = pitch_of(out->biWidth, out->biBitCount), height = magnitude(out->biHeight);
	canvas to = {about->lpOutput, pitch, cut(self->kind, in->biWidth), cut(self->kind, magnitude(in->biHeight)), out->biBitCount, out->biCompression == BI_BITFIELDS,
		height != cut(self->kind, magnitude(in->biHeight))};
	if (out->biHeight < 0) {
		to.bits += (LONG_PTR)(height - 1) * pitch;
		to.line = -pitch;
	}
	return self->kind->draw(self, in, about->lpInput, in->biSizeImage, &to);
}

/* ---- the other direction ---- */

static LRESULT compress_query(const codec *kind, const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out)
{
	if (!kind->pack)
		return ICERR_UNSUPPORTED;
	if (!in || in->biCompression != BI_RGB || in->biHeight < 0 || !kind->takes(in))
		return ICERR_BADFORMAT;
	return !out || (out->biCompression == kind->packed && out->biBitCount == kind->packs(in) && out->biWidth == cut(kind, in->biWidth) && out->biHeight == cut(kind, in->biHeight)) ?
		ICERR_OK : ICERR_BADFORMAT;
}

static LRESULT compress_format(const codec *kind, const BITMAPINFOHEADER *in, BITMAPINFOHEADER *out)
{
	const LRESULT fits = compress_query(kind, in, NULL);
	if (fits)
		return fits;
	const WORD depth = kind->packs(in);
	const DWORD colours = depth == 8 ? 256 * sizeof(RGBQUAD) : 0;
	if (!out)
		return (LRESULT)(sizeof *out + colours);
	memset(out, 0, sizeof *out + colours);
	out->biSize = sizeof *out;
	out->biWidth = cut(kind, in->biWidth);
	out->biHeight = cut(kind, in->biHeight);
	out->biPlanes = 1;
	out->biBitCount = depth;
	out->biCompression = kind->packed;
	out->biSizeImage = kind->most(out->biWidth, out->biHeight, depth);
	if (colours)
		memcpy(out + 1, (const BYTE *)in + in->biSize, colour_count(in) * sizeof(RGBQUAD));
	return ICERR_OK;
}

static LRESULT compress(instance *self, const ICCOMPRESS *about)
{
	const LRESULT fits = compress_query(self->kind, about->lpbiInput, about->lpbiOutput);
	if (fits)
		return fits;
	const BOOL whole = about->dwFlags & ICCOMPRESS_KEYFRAME || !about->lpPrev || !about->lpbiPrev;
	about->lpbiOutput->biSizeImage = self->kind->pack(self, about->lpbiInput, about->lpInput, whole ? NULL : about->lpPrev, about->lpbiOutput->biBitCount, about->lpOutput);
	if (about->lpckid)
		*about->lpckid = cktypeDIBcompressed;
	if (about->lpdwFlags)
		*about->lpdwFlags = whole ? AVIIF_KEYFRAME : 0;
	return ICERR_OK;
}

/* ---- the driver ---- */

static LRESULT information(const codec *kind, ICINFO *out, DWORD size)
{
	if (!out)
		return sizeof *out;
	if (size < sizeof *out)
		return 0;
	memset(out, 0, sizeof *out);
	out->dwSize = sizeof *out;
	out->fccType = ICTYPE_VIDEO;
	out->fccHandler = kind->handler;
	out->dwFlags = kind->flags;
	out->dwVersion = kind->version;
	out->dwVersionICM = ICVERSION;
	lstrcpynW(out->szName, kind->name, ARRAYSIZE(out->szName));
	lstrcpynW(out->szDescription, kind->description, ARRAYSIZE(out->szDescription));
	return sizeof *out;
}

static LRESULT put_number(DWORD *out, DWORD value)
{
	if (!out)
		return ICERR_BADPARAM;
	*out = value;
	return ICERR_OK;
}
