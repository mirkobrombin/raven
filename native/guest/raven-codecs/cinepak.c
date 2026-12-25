/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* iccvid.dll, Cinepak: each strip of a picture has two books of small squares, and its squares of four by four name one of the first, doubled, or
 * four of the second. */
#include "codec.h"

#define MOST_STRIPS 32

typedef struct {
	/* The colours of the four pixels, and whether they are only light. */
	BYTE red[4], green[4], blue[4];
} square;

typedef struct {
	square doubled[256], plain[256];
} books;

typedef struct {
	LONG count;
	books strips[MOST_STRIPS];
} memory;

static BOOL reads(const BITMAPINFOHEADER *in) { return in->biCompression == mmioFOURCC('c', 'v', 'i', 'd') || in->biCompression == mmioFOURCC('C', 'V', 'I', 'D'); }
static BOOL draws(const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out)
{
	return (void)in, out->biBitCount == 8 || out->biBitCount == 16 || out->biBitCount == 24 || out->biBitCount == 32;
}
static WORD depth(const BITMAPINFOHEADER *in) { return (void)in, 24; }

static int short_at(const BYTE *data) { return data[0] << 8 | data[1]; }
static int size_at(const BYTE *data) { return data[0] << 16 | data[1] << 8 | data[2]; }

static LRESULT begin(instance *self, const BITMAPINFOHEADER *in)
{
	(void)in;
	if (!self->memory && !(self->memory = ALLOC(sizeof(memory))))
		return ICERR_MEMORY;
	memset(self->memory, 0, sizeof(memory));
	return ICERR_OK;
}

/* Reads a book, whole or only where the bits of a mask are set; without colour a square is its light alone. */
static void read_book(square *book, const BYTE *data, const BYTE *end, BOOL some, BOOL grey)
{
	const int size = grey ? 4 : 6;
	DWORD mask = 0;
	for (int index = 0; index < 256; ++index) {
		if (some) {
			if (!(index & 31)) {
				if (end - data < 4)
					return;
				mask = (DWORD)short_at(data) << 16 | (DWORD)short_at(data + 2);
				data += 4;
			}
			const BOOL here = mask >> 31;
			mask <<= 1;
			if (!here)
				continue;
		}
		if (end - data < size)
			return;
		const int u = grey ? 0 : (signed char)data[4], v = grey ? 0 : (signed char)data[5];
		for (int pixel = 0; pixel < 4; ++pixel) {
			book[index].red[pixel] = clip(data[pixel] + 2 * v);
			book[index].green[pixel] = clip(data[pixel] - u / 2 - v);
			book[index].blue[pixel] = clip(data[pixel] + 2 * u);
		}
		data += size;
	}
}

/* The canvas has its first line below, and the picture its first one above. */
static void put(const canvas *to, LONG x, LONG y, const square *from, int pixel)
{
	if (x < to->width && y < to->height)
		put_pixel(to, x, to->height - 1 - y, from->red[pixel], from->green[pixel], from->blue[pixel]);
}

static void put_square(const canvas *to, LONG x, LONG y, const books *books, const BYTE *names, BOOL four)
{
	for (int pixel = 0; pixel < 16; ++pixel) {
		const int right = pixel & 3, down = pixel >> 2, quarter = (down & 2) | right >> 1;
		if (four)
			put(to, x + right, y + down, &books->plain[names[quarter]], (down & 1) << 1 | (right & 1));
		else
			put(to, x + right, y + down, &books->doubled[names[0]], quarter);
	}
}
