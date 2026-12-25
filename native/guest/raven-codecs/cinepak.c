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

/* The squares of a strip: 0x30 says of each whether it is of four, 0x31 whether it is there at all too, and in 0x32 none is of four. */
static void read_squares(const canvas *to, const books *books, const RECT *place, const BYTE *data, const BYTE *end, int kind)
{
	DWORD bits = 0;
	int left = 0;
	for (LONG y = place->top; y < place->bottom; y += 4)
		for (LONG x = place->left; x < place->right; x += 4) {
			BOOL four = FALSE;
			for (int question = kind == 0x31 ? 0 : 1; question < 2 && kind != 0x32; ++question) {
				if (!left) {
					if (end - data < 4)
						return;
					bits = (DWORD)short_at(data) << 16 | (DWORD)short_at(data + 2);
					data += 4;
					left = 32;
				}
				const BOOL yes = bits >> 31;
				bits <<= 1;
				--left;
				if (!question && !yes)
					goto next;
				four = yes;
			}
			if (end - data < (four ? 4 : 1))
				return;
			put_square(to, x, y, books, data, four);
			data += four ? 4 : 1;
		next:;
		}
}

static LRESULT draw(instance *self, const BITMAPINFOHEADER *in, const BYTE *data, DWORD size, const canvas *to)
{
	const BYTE *end = data + size;
	if (!self->memory && begin(self, in))
		return ICERR_MEMORY;
	memory *const kept = self->memory;
	if (size < 10)
		return ICERR_ERROR;
	const BOOL own = data[0] & 1;
	const int strips = short_at(data + 8);
	LONG top = 0;
	if (size_at(data + 1) >= 10 && (DWORD)size_at(data + 1) < size)
		end = data + size_at(data + 1);
	data += 10;
	for (int strip = 0; strip < strips && strip < MOST_STRIPS && end - data >= 12; ++strip) {
		const int length = size_at(data + 1);
		const BYTE *const next = length < 12 || length > end - data ? end : data + length;
		RECT place = {short_at(data + 6), short_at(data + 4), short_at(data + 10), short_at(data + 8)};
		books *const mine = &kept->strips[strip];
		/* A strip that starts at nothing goes below the last. */
		if (!place.top) {
			place.top = top;
			place.bottom += top;
		}
		top = place.bottom;
		if (strip && !own)
			*mine = kept->strips[strip - 1];
		for (data += 12; next - data >= 4;) {
			const int kind = data[0], part = size_at(data + 1);
			const BYTE *const past = part < 4 || part > next - data ? next : data + part;
			if (kind >= 0x20 && kind < 0x28)
				read_book(kind & 2 ? mine->doubled : mine->plain, data + 4, past, kind & 1, kind & 4);
			else if (kind >= 0x30 && kind <= 0x32)
				read_squares(to, mine, &place, data + 4, past, kind);
			data = past;
		}
		data = next;
	}
	return ICERR_OK;
}

const codec this_codec = {mmioFOURCC('c', 'v', 'i', 'd'), VIDCF_QUALITY | VIDCF_CRUNCH | VIDCF_TEMPORAL, 0x10000, L"Cinepak", L"Cinepak decoder", 10000, 15, reads, draws,
	depth, 1, TRUE, begin, draw};
