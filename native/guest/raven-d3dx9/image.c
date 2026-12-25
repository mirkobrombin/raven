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

static HRESULT open_dds(const BYTE *data, UINT size, image_file *out)
{
	dds_header header;
	if (size < sizeof header)
		return D3DXERR_INVALIDDATA;
	memcpy(&header, data, sizeof header);
	D3DXIMAGE_INFO *const info = &out->info;
	info->Width = header.width;
	info->Height = header.height;
	info->Depth = 1;
	info->MipLevels = MAX(header.levels, 1);
	info->ImageFileFormat = D3DXIFF_DDS;
	info->ResourceType = D3DRTYPE_TEXTURE;
	info->Format = dds_pixels((const DWORD *)&header.format);
	if (header.size != 124 || info->Format == D3DFMT_UNKNOWN || !info->Width || !info->Height || info->Width > 1 << 16 || info->Height > 1 << 16)
		return D3DXERR_INVALIDDATA;
	if (header.caps2 & DDS_VOLUME) {
		info->Depth = MIN(MAX(header.depth, 1), 1 << 12);
		info->ResourceType = D3DRTYPE_VOLUMETEXTURE;
	} else if (header.caps2 & DDS_CUBE) {
		if ((header.caps2 & DDS_ALL_FACES) != DDS_ALL_FACES || info->Width != info->Height)
			return D3DXERR_INVALIDDATA;
		info->ResourceType = D3DRTYPE_CUBETEXTURE;
	}
	out->format = format_of(info->Format);
	out->bits = data + sizeof header;
	out->size = size - sizeof header;
	out->row_pitch = row_bytes(out->format, info->Width);
	if (info->Format == D3DFMT_P8) {
		if (out->size < sizeof out->palette)
			return D3DXERR_INVALIDDATA;
		memcpy(out->palette, out->bits, sizeof out->palette);
		out->indexed = TRUE;
		out->bits += sizeof out->palette;
		out->size -= sizeof out->palette;
	}
	/* A file cut short still gives the levels it holds. */
	size_t whole = 0;
	UINT level = 0;
	for (; level < MIN(info->MipLevels, 17); ++level) {
		whole += level_size(out, level);
		if (whole * (info->ResourceType == D3DRTYPE_CUBETEXTURE ? 6 : 1) > out->size)
			break;
	}
	if (!level)
		return D3DXERR_INVALIDDATA;
	info->MipLevels = level;
	return D3D_OK;
}

BOOL image_level(const image_file *file, UINT face, UINT level, picture *out)
{
	if (level >= file->info.MipLevels || (face && file->info.ResourceType != D3DRTYPE_CUBETEXTURE) || face > 5)
		return FALSE;
	size_t place = 0, whole = 0;
	for (UINT before = 0; before < file->info.MipLevels; ++before) {
		if (before < level)
			place += level_size(file, before);
		whole += level_size(file, before);
	}
	memset(out, 0, sizeof *out);
	out->format = file->format;
	out->width = out->whole_width = MAX(file->info.Width >> level, 1);
	out->height = out->whole_height = MAX(file->info.Height >> level, 1);
	out->depth = MAX(file->info.Depth >> level, 1);
	out->row_pitch = level ? row_bytes(file->format, out->width) : file->row_pitch;
	out->slice_pitch = out->row_pitch * row_count(file->format, out->height);
	out->bits = (BYTE *)file->bits + face * whole + place;
	out->palette = file->indexed ? file->palette : NULL;
	return TRUE;
}

/* Room for the pixels made of a file that has them in another form. */
static BOOL make_room(image_file *out, D3DFORMAT format, UINT width, UINT height, D3DXIMAGE_FILEFORMAT kind, BOOL pixels)
{
	out->format = format_of(format);
	out->info.Width = width;
	out->info.Height = height;
	out->info.Depth = out->info.MipLevels = 1;
	out->info.Format = format;
	out->info.ResourceType = D3DRTYPE_TEXTURE;
	out->info.ImageFileFormat = kind;
	if (!out->format || !width || !height || width > 1 << 16 || height > 1 << 16)
		return FALSE;
	out->row_pitch = row_bytes(out->format, width);
	if (!pixels)
		return TRUE;
	out->bits = out->made = ALLOC((size_t)out->row_pitch * height);
	return out->made != NULL;
}

/* Targa. */

static UINT little(const BYTE *at)
{
	return at[0] | at[1] << 8;
}
