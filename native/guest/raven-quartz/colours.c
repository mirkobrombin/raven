/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that turns pictures from one kind of RGB into another. */
#include "convert.h"

/* What a kind of pixels is made of: the subtype, its bits, and the masks of 16 bit ones. */
typedef struct {
	const GUID *subtype;
	WORD bits;
	DWORD masks[3];
} pixel_kind;

static const pixel_kind kinds[] = {
	{&MEDIASUBTYPE_ARGB32, 32, {0}}, {&MEDIASUBTYPE_RGB32, 32, {0}}, {&MEDIASUBTYPE_RGB24, 24, {0}}, {&MEDIASUBTYPE_RGB565, 16, {0xf800, 0x7e0, 0x1f}},
	{&MEDIASUBTYPE_RGB555, 16, {0x7c00, 0x3e0, 0x1f}}, {&MEDIASUBTYPE_RGB8, 8, {0}}
};

typedef struct {
	converter base;
	/* The colours of the input as they are looked up, and the nearest of the output's for every five bits of each part. */
	RGBQUAD colours[256];
	BYTE nearest[1 << 15];
} colours;

enum { OWN_COLOURS = 226 };

static const BITMAPINFOHEADER *header_of(const AM_MEDIA_TYPE *type) { return &((const VIDEOINFOHEADER *)type->pbFormat)->bmiHeader; }
static const void *behind(const AM_MEDIA_TYPE *type) { return type->pbFormat + sizeof(VIDEOINFOHEADER); }

static const pixel_kind *kind_of(const AM_MEDIA_TYPE *type)
{
	for (ULONG index = 0; index < ARRAYSIZE(kinds); ++index)
		if (same(kinds[index].subtype, &type->subtype))
			return &kinds[index];
	return NULL;
}

static BOOL is_understood(const AM_MEDIA_TYPE *type)
{
	const pixel_kind *const kind = kind_of(type);
	if (!kind || !same(&type->majortype, &MEDIATYPE_Video) || !same(&type->formattype, &FORMAT_VideoInfo) || !type->pbFormat || type->cbFormat < sizeof(VIDEOINFOHEADER))
		return FALSE;
	const BITMAPINFOHEADER *const header = header_of(type);
	const DWORD room = type->cbFormat - sizeof(VIDEOINFOHEADER);
	if (header->biBitCount != kind->bits || header->biWidth <= 0 || !header->biHeight || magnitude(header->biHeight) > 0x7fff || header->biWidth > 0x7fff)
		return FALSE;
	if (header->biCompression == BI_BITFIELDS)
		return kind->bits == 16 && room >= sizeof kind->masks && !memcmp(behind(type), kind->masks, sizeof kind->masks);
	if (header->biCompression != BI_RGB)
		return FALSE;
	return kind->bits != 8 || (header->biClrUsed <= 256 && room >= (header->biClrUsed ? header->biClrUsed : 256) * sizeof(RGBQUAD));
}

static HRESULT colours_takes(converter *self, const AM_MEDIA_TYPE *type) { return (void)self, is_understood(type) ? S_OK : VFW_E_TYPE_NOT_ACCEPTED; }

/* The picture keeps its size, though a wider output takes it with an unused edge. */
static HRESULT colours_gives(converter *self, const AM_MEDIA_TYPE *type)
{
	const BITMAPINFOHEADER *const from = header_of(&input_of(self)->type);
	return is_understood(type) && header_of(type)->biWidth >= from->biWidth && magnitude(header_of(type)->biHeight) == magnitude(from->biHeight) ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
}

/* Six shades of red and green and of blue, and ten greys between them. */
static void own_colours(RGBQUAD out[OWN_COLOURS])
{
	ULONG count = 0;
	for (int red = 0; red < 6; ++red)
		for (int green = 0; green < 6; ++green)
			for (int blue = 0; blue < 6; ++blue)
				out[count++] = (RGBQUAD){blue * 51, green * 51, red * 51, 0};
	for (int grey = 1; count < OWN_COLOURS; ++grey) {
		const BYTE shade = grey * 255 / 11;
		out[count++] = (RGBQUAD){shade, shade, shade, 0};
	}
}
