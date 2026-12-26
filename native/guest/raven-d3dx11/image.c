/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Image files: DDS with either of its headers, and what the system's codecs know. */
#include "helper.h"

/* What a DDS file starts with, and what follows when the format has no older name. */
typedef struct {
	DWORD magic, size, flags, height, width, pitch, depth, levels, reserved[11], format[8], caps, caps2, unused[3];
} old_header;

typedef struct {
	DWORD format, dimension, misc, elements, more;
} new_header;

enum { DDS_CUBE = 0x200, DDS_ALL_FACES = 0xfc00, DDS_VOLUME = 0x200000, CUBE = 4, LINE = 2, PLANE = 3, SOLID = 4 };

static size_t level_size(const image *file, UINT level)
{
	const UINT width = MAX(file->info.Width >> level, 1), height = MAX(file->info.Height >> level, 1), depth = MAX(file->info.Depth >> level, 1);
	return (size_t)row_bytes(file->format, width) * row_count(file->format, height) * depth;
}

static HRESULT open_dds(const BYTE *data, SIZE_T size, image *out)
{
	old_header header;
	new_header more = {0, PLANE, 0, 1, 0};
	image_info *const info = &out->info;
	SIZE_T start = sizeof header;
	if (size < sizeof header)
		return E_FAIL;
	memcpy(&header, data, sizeof header);
	const BOOL cube = header.caps2 & DDS_CUBE, solid = header.caps2 & DDS_VOLUME;
	D3DFORMAT old = D3DFMT_UNKNOWN;
	if (header.size != 124 || !header.width || !header.height || header.width > 1 << 16 || header.height > 1 << 16)
		return E_FAIL;
	if (header.format[1] & 4 && header.format[2] == NAMED_FORMAT('D', 'X', '1', '0')) {
		if (size < sizeof header + sizeof more)
			return E_FAIL;
		memcpy(&more, data + sizeof header, sizeof more);
		start += sizeof more;
		out->format = pixels_of((DXGI_FORMAT)more.format, &out->srgb);
		if (more.dimension < LINE || more.dimension > SOLID || !more.elements || more.elements > 2048)
			return E_FAIL;
		info->Format = (DXGI_FORMAT)more.format;
	} else {
		if (cube && (header.caps2 & DDS_ALL_FACES) != DDS_ALL_FACES)
			return E_FAIL;
		more.dimension = solid ? SOLID : PLANE;
		more.misc = cube ? CUBE : 0;
		old = dds_pixels(header.format);
		if (old == D3DFMT_UNKNOWN && header.format[1] & 4)
			old = (D3DFORMAT)header.format[2];
		info->Format = format_from_old(old);
		/* Files name the two orders of ten bits a color the wrong way around, and are read as they are written. */
		if (old == D3DFMT_A2B10G10R10)
			old = D3DFMT_A2R10G10B10;
		else if (old == D3DFMT_A2R10G10B10)
			old = D3DFMT_A2B10G10R10;
		out->format = format_of(old);
		if (!out->format)
			out->format = pixels_of(info->Format, &out->srgb);
	}
	if (!out->format || info->Format == DXGI_FORMAT_UNKNOWN)
		return E_FAIL;
	info->Width = header.width;
	info->Height = more.dimension == LINE ? 1 : header.height;
	info->Depth = more.dimension == SOLID ? MIN(MAX(header.depth, 1), 2048) : 1;
	info->ArraySize = more.elements * (more.misc & CUBE ? 6 : 1);
	info->MipLevels = MIN(MAX(header.levels, 1), 17);
	info->MiscFlags = more.misc & CUBE;
	info->ResourceDimension = more.dimension;
	info->ImageFileFormat = D3DX_DDS;
	out->bits = data + start;
	out->size = size - start;
	if (old == D3DFMT_P8) {
		if (out->size < sizeof out->coded.palette)
			return E_FAIL;
		memcpy(out->coded.palette, out->bits, sizeof out->coded.palette);
		out->coded.indexed = TRUE;
		out->bits += sizeof out->coded.palette;
		out->size -= sizeof out->coded.palette;
	}
	return S_OK;
}

static BOOL coded_kind(const BYTE *data, SIZE_T size, image_kind *out)
{
	DWORD first;
	if (size < 12)
		return FALSE;
	memcpy(&first, data, sizeof first);
	if (first == NAMED_FORMAT(0x89, 'P', 'N', 'G'))
		*out = D3DX_PNG;
	else if ((first & 0xffffff) == 0xffd8ff)
		*out = D3DX_JPG;
	else if ((first & 0xffff) == 0x4d42)
		*out = D3DX_BMP;
	else if (first == NAMED_FORMAT('G', 'I', 'F', '8'))
		*out = D3DX_GIF;
	else if (first == NAMED_FORMAT('I', 'I', 42, 0) || first == NAMED_FORMAT('M', 'M', 0, 42))
		*out = D3DX_TIFF;
	else if ((first & 0xffffff) == (NAMED_FORMAT('I', 'I', 0xbc, 0) & 0xffffff))
		*out = D3DX_WMP;
	else
		return FALSE;
	return TRUE;
}

HRESULT image_open(const void *data, SIZE_T size, BOOL pixels, image *out)
{
	const BYTE *const bytes = data;
	image_kind kind;
	memset(out, 0, sizeof *out);
	if (size >= 4 && !memcmp(bytes, "DDS ", 4))
		return open_dds(bytes, size, out);
	if (!coded_kind(bytes, size, &kind) || size > MAXINT || FAILED(open_coded(bytes, (UINT)size, pixels, (D3DXIMAGE_FILEFORMAT)kind, &out->coded))) {
		image_close(out);
		return E_FAIL;
	}
	const image_info info = {out->coded.info.Width, out->coded.info.Height, 1, 1, 1, 0, DXGI_FORMAT_R8G8B8A8_UNORM, PLANE, kind};
	out->info = info;
	out->format = out->coded.format;
	return S_OK;
}

BOOL image_part(const image *file, UINT element, UINT level, picture *out)
{
	if (level >= file->info.MipLevels || element >= file->info.ArraySize)
		return FALSE;
	if (file->coded.format)
		return image_level(&file->coded, 0, 0, out);
	size_t place = 0, whole = 0;
	for (UINT before = 0; before < file->info.MipLevels; ++before) {
		if (before < level)
			place += level_size(file, before);
		whole += level_size(file, before);
	}
	const size_t own = level_size(file, level);
	place += element * whole;
	if (place > file->size || own > file->size - place)
		return FALSE;
	memset(out, 0, sizeof *out);
	out->format = file->format;
	out->width = out->whole_width = MAX(file->info.Width >> level, 1);
	out->height = out->whole_height = MAX(file->info.Height >> level, 1);
	out->depth = MAX(file->info.Depth >> level, 1);
	out->row_pitch = row_bytes(file->format, out->width);
	out->slice_pitch = out->row_pitch * row_count(file->format, out->height);
	out->bits = (BYTE *)file->bits + place;
	out->palette = file->coded.indexed ? file->coded.palette : NULL;
	return TRUE;
}

void image_close(image *file)
{
	close_image(&file->coded);
}
