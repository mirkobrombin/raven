/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Image files read: DDS, Targa, the portable maps and Radiance here, bitmaps, JPEG and PNG through the system's codecs. */
#include "d3dx.h"

#include <wincodec.h>

#define FOURCC(a, b, c, d) ((DWORD)(a) | (DWORD)(b) << 8 | (DWORD)(c) << 16 | (DWORD)(d) << 24)

typedef struct {
	DWORD size, flags, fourcc, bits, red, green, blue, alpha;
} dds_format;

typedef struct {
	DWORD magic, size, flags, height, width, pitch, depth, levels, reserved[11];
	dds_format format;
	DWORD caps, caps2, caps3, caps4, last;
} dds_header;

enum { DDS_ALPHA = 1, DDS_ONLY_ALPHA = 2, DDS_FOURCC = 4, DDS_INDEXED = 0x20, DDS_RGB = 0x40, DDS_GRAY = 0x20000, DDS_SIGNED = 0x80000 };
enum { DDS_CUBE = 0x200, DDS_ALL_FACES = 0xfc00, DDS_VOLUME = 0x200000 };

static UINT64 mask_of(const pixel_format *format, int channel)
{
	return format->bits[channel] ? ((1ull << format->bits[channel]) - 1) << format->shifts[channel] : 0;
}

/* The format the eight numbers of a DDS file describe. */
D3DFORMAT dds_pixels(const DWORD numbers[8])
{
	const dds_format own = {numbers[0], numbers[1], numbers[2], numbers[3], numbers[4], numbers[5], numbers[6], numbers[7]}, *const format = &own;
	if (format->flags & DDS_FOURCC)
		return format_of((D3DFORMAT)format->fourcc) ? (D3DFORMAT)format->fourcc : D3DFMT_UNKNOWN;
	if (format->flags & DDS_INDEXED)
		return format->bits == 8 ? D3DFMT_P8 : D3DFMT_UNKNOWN;
	const DWORD alpha = format->flags & (DDS_ALPHA | DDS_ONLY_ALPHA) || format->flags & DDS_SIGNED ? format->alpha : 0;
	static const D3DFORMAT choices[] = {D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_A8B8G8R8, D3DFMT_X8B8G8R8, D3DFMT_R8G8B8, D3DFMT_R5G6B5,
		D3DFMT_X1R5G5B5, D3DFMT_A1R5G5B5, D3DFMT_A4R4G4B4, D3DFMT_X4R4G4B4, D3DFMT_R3G3B2, D3DFMT_A8R3G3B2, D3DFMT_A2R10G10B10,
		D3DFMT_A2B10G10R10, D3DFMT_G16R16, D3DFMT_A8, D3DFMT_L8, D3DFMT_L16, D3DFMT_A8L8, D3DFMT_A4L4, D3DFMT_V8U8, D3DFMT_Q8W8V8U8,
		D3DFMT_V16U16, D3DFMT_L6V5U5, D3DFMT_X8L8V8U8, D3DFMT_A2W10V10U10};
	for (size_t index = 0; index < COUNT(choices); ++index) {
		const pixel_format *const own = format_of(choices[index]);
		if (own->bytes * 8u != format->bits || !own->is_signed != !(format->flags & DDS_SIGNED) ||
			(own->kind == PIXEL_GRAY) != !!(format->flags & DDS_GRAY))
			continue;
		const BOOL only_alpha = own->id == D3DFMT_A8;
		if (only_alpha != !!(format->flags & DDS_ONLY_ALPHA) || mask_of(own, 0) != alpha)
			continue;
		if (only_alpha || (mask_of(own, 1) == format->red && (own->kind == PIXEL_GRAY ||
			(mask_of(own, 2) == format->green && mask_of(own, 3) == format->blue))))
			return own->id;
	}
	return D3DFMT_UNKNOWN;
}

static size_t level_size(const image_file *file, UINT level)
{
	const UINT width = MAX(file->info.Width >> level, 1), height = MAX(file->info.Height >> level, 1), depth = MAX(file->info.Depth >> level, 1);
	return (size_t)row_bytes(file->format, width) * row_count(file->format, height) * depth;
}
