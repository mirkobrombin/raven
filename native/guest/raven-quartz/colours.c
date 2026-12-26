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

static HRESULT colours_offer(converter *self, ULONG index, AM_MEDIA_TYPE *out)
{
	const AM_MEDIA_TYPE *const input = &input_of(self)->type;
	const BITMAPINFOHEADER *const from = header_of(input);
	if (index >= ARRAYSIZE(kinds))
		return VFW_S_NO_MORE_ITEMS;
	const pixel_kind *const kind = &kinds[index];
	/* What the input has behind its header stays there, below what the output needs. */
	union {
		RGBQUAD palette[256];
		DWORD masks[3];
	} more = {0};
	ULONG size = min(input->cbFormat - sizeof(VIDEOINFOHEADER), sizeof more);
	BITMAPINFOHEADER header = {.biSize = sizeof header, .biWidth = from->biWidth, .biHeight = magnitude(from->biHeight), .biPlanes = 1, .biBitCount = kind->bits,
		.biSizeImage = size_of_lines(from->biWidth, from->biHeight, kind->bits)};
	memcpy(&more, behind(input), size);
	if (kind->bits == 16) {
		header.biCompression = BI_BITFIELDS;
		memcpy(more.masks, kind->masks, sizeof more.masks);
		size = max(size, sizeof more.masks);
	} else if (kind->bits == 8 && from->biBitCount == 8) {
		header.biClrUsed = from->biClrUsed;
		header.biClrImportant = from->biClrImportant;
	} else if (kind->bits == 8) {
		header.biClrUsed = header.biClrImportant = OWN_COLOURS;
		memset(&more, 0, sizeof more);
		own_colours(more.palette);
		size = sizeof more;
	}
	return picture_type(input, &header, kind->subtype, &more, size, out);
}

static LONG colours_room(converter *self)
{
	const BITMAPINFOHEADER *const to = header_of(&output_of(self)->type);
	return size_of_lines(to->biWidth, to->biHeight, to->biBitCount);
}

/* ---- the pixels ---- */

static ULONG palette_of(const AM_MEDIA_TYPE *type, RGBQUAD out[256])
{
	const ULONG count = header_of(type)->biClrUsed ? header_of(type)->biClrUsed : 256;
	memset(out, 0, 256 * sizeof *out);
	memcpy(out, behind(type), count * sizeof *out);
	return count;
}

static HRESULT colours_begin(converter *self)
{
	colours *const mine = (colours *)self;
	if (header_of(&input_of(self)->type)->biBitCount == 8)
		palette_of(&input_of(self)->type, mine->colours);
	if (header_of(&output_of(self)->type)->biBitCount != 8)
		return S_OK;
	RGBQUAD to[256];
	const ULONG count = palette_of(&output_of(self)->type, to);
	for (int value = 0; value < ARRAYSIZE(mine->nearest); ++value) {
		const int red = (value >> 10) * 255 / 31, green = (value >> 5 & 31) * 255 / 31, blue = (value & 31) * 255 / 31;
		int best = MAXLONG;
		for (ULONG at = 0; at < count && best; ++at) {
			const int apart = (to[at].rgbRed - red) * (to[at].rgbRed - red) + (to[at].rgbGreen - green) * (to[at].rgbGreen - green) + (to[at].rgbBlue - blue) * (to[at].rgbBlue - blue);
			if (apart < best) {
				best = apart;
				mine->nearest[value] = at;
			}
		}
	}
	return S_OK;
}

static BYTE widen(DWORD value, DWORD bits) { return value << (8 - bits) | value >> (2 * bits - 8); }

/* A pixel as 0xAARRGGBB. */
static DWORD get(const colours *self, const pixel_kind *kind, const BYTE *line, LONG at)
{
	const BYTE *const bytes = line + at * kind->bits / 8;
	if (kind->bits == 32)
		return *(const UNALIGNED DWORD *)bytes;
	if (kind->bits == 24)
		return bytes[0] | bytes[1] << 8 | bytes[2] << 16;
	if (kind->bits == 8) {
		const RGBQUAD colour = self->colours[*bytes];
		return colour.rgbBlue | colour.rgbGreen << 8 | colour.rgbRed << 16;
	}
	const WORD value = *(const UNALIGNED WORD *)bytes;
	return kind->masks[1] == 0x7e0 ? widen(value & 31, 5) | widen(value >> 5 & 63, 6) << 8 | widen(value >> 11, 5) << 16 :
		widen(value & 31, 5) | widen(value >> 5 & 31, 5) << 8 | widen(value >> 10 & 31, 5) << 16;
}

static void put(const colours *self, const pixel_kind *kind, BYTE *line, LONG at, DWORD value)
{
	BYTE *const bytes = line + at * kind->bits / 8;
	if (kind->bits == 32)
		*(UNALIGNED DWORD *)bytes = value;
	else if (kind->bits == 24) {
		bytes[0] = value;
		bytes[1] = value >> 8;
		bytes[2] = value >> 16;
	} else if (kind->bits == 8)
		*bytes = self->nearest[(value >> 9 & 0x7c00) | (value >> 6 & 0x3e0) | (value >> 3 & 31)];
	else
		*(UNALIGNED WORD *)bytes = kind->masks[1] == 0x7e0 ? (value >> 8 & 0xf800) | (value >> 5 & 0x7e0) | (value >> 3 & 31) :
			(value >> 9 & 0x7c00) | (value >> 6 & 0x3e0) | (value >> 3 & 31);
}

/* The line of a picture, counted from the top. */
static BYTE *line_of(BYTE *bytes, const BITMAPINFOHEADER *header, LONG at)
{
	const LONG height = magnitude(header->biHeight);
	return bytes + (SIZE_T)size_of_lines(header->biWidth, 1, header->biBitCount) * (header->biHeight > 0 ? height - 1 - at : at);
}

static HRESULT colours_convert(converter *self, IMediaSample *sample)
{
	const AM_MEDIA_TYPE *const input = &input_of(self)->type;
	const BITMAPINFOHEADER *const from = header_of(input);
	const BOOL last = IMediaSample_IsDiscontinuity(sample) == S_OK;
	REFERENCE_TIME start, stop;
	LONGLONG first, end;
	IMediaSample *next;
	BYTE *bytes, *out;
	HRESULT status;
	if (FAILED(status = IMediaSample_GetPointer(sample, &bytes)))
		return status;
	if (IMediaSample_GetActualDataLength(sample) < size_of_lines(from->biWidth, from->biHeight, from->biBitCount))
		return VFW_E_BUFFER_UNDERFLOW;
	if (FAILED(status = take_output(self, &next)))
		return status;
	const BITMAPINFOHEADER *const to = header_of(&output_of(self)->type);
	const pixel_kind *const got = kind_of(input), *const wanted = kind_of(&output_of(self)->type);
	if (IMediaSample_GetSize(next) < colours_room(self))
		status = VFW_E_BUFFER_OVERFLOW;
	else if (SUCCEEDED(status = IMediaSample_GetPointer(next, &out))) {
		for (LONG line = 0; line < magnitude(from->biHeight); ++line) {
			const BYTE *const source = line_of(bytes, from, line);
			BYTE *const target = line_of(out, to, line);
			for (LONG at = 0; at < from->biWidth; ++at)
				put((colours *)self, wanted, target, at, get((colours *)self, got, source, at));
		}
		const HRESULT timed = IMediaSample_GetTime(sample, &start, &stop);
		IMediaSample_SetActualDataLength(next, colours_room(self));
		IMediaSample_SetTime(next, SUCCEEDED(timed) ? &start : NULL, timed == S_OK ? &stop : NULL);
		if (IMediaSample_GetMediaTime(sample, &first, &end) == S_OK)
			IMediaSample_SetMediaTime(next, &first, &end);
		IMediaSample_SetSyncPoint(next, IMediaSample_IsSyncPoint(sample) == S_OK);
		IMediaSample_SetPreroll(next, IMediaSample_IsPreroll(sample) == S_OK);
		IMediaSample_SetDiscontinuity(next, last);
		status = deliver(output_of(self), next);
	}
	IMediaSample_Release(next);
	return status;
}

static const conversion colours_how = {.input_name = L"Input", .output_name = L"XForm Out", .takes = colours_takes, .gives = colours_gives, .offer = colours_offer,
	.room = colours_room, .begin = colours_begin, .convert = colours_convert};

HRESULT make_colours(IUnknown *outer, REFIID iid, void **out)
{
	return hand_over((filter *)make_converter(sizeof(colours), &CLSID_Colour, outer, &colours_how), iid, out);
}
