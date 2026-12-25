/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the helper library of Direct3D 10 or 11 makes of images and textures, written down line by line. */
#define COBJMACROS
#include <initguid.h>
#include <stddef.h>
#include <windows.h>
#include "../../native/guest/raven-d3dx11/interface.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#if DIRECT3D == 11
#include "d3dx11_answers.inc"
#else
#include "d3dx10_answers.inc"
#endif
#endif

#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)
#define LENGTH(array) ((int)(sizeof (array) / sizeof *(array)))

static const BYTE png_alpha[] = {
	137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 4, 0, 0, 0, 2, 8, 6, 0, 0,
	0, 127, 168, 125, 99, 0, 0, 0, 35, 73, 68, 65, 84, 120, 218, 99, 248, 207, 192, 240, 31, 8, 27, 128, 148, 131, 128, 130,
	1, 3, 3, 131, 129, 130, 128, 3, 80, 180, 1, 44, 206, 240, 31, 0, 173, 218, 10, 57, 195, 190, 12, 69, 0, 0, 0, 0,
	73, 69, 78, 68, 174, 66, 96, 130,
};
static const BYTE png_plain[] = {
	137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 4, 0, 0, 0, 2, 8, 2, 0, 0,
	0, 240, 202, 234, 52, 0, 0, 0, 23, 73, 68, 65, 84, 120, 218, 99, 248, 207, 192, 192, 0, 198, 2, 10, 6, 12, 6, 10,
	2, 112, 62, 0, 87, 140, 6, 187, 11, 217, 230, 43, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130,
};
static const BYTE png_gray[] = {
	137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 4, 0, 0, 0, 2, 8, 0, 0, 0,
	0, 90, 195, 34, 191, 0, 0, 0, 18, 73, 68, 65, 84, 120, 218, 99, 96, 8, 93, 245, 159, 129, 147, 131, 157, 13, 0, 13,
	162, 2, 29, 4, 226, 102, 47, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130,
};
static const BYTE png_deep[] = {
	137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 2, 0, 0, 0, 1, 16, 6, 0, 0,
	0, 164, 178, 163, 201, 0, 0, 0, 24, 73, 68, 65, 84, 120, 218, 99, 248, 255, 159, 129, 65, 200, 4, 72, 50, 50, 48, 49,
	48, 55, 48, 0, 0, 54, 13, 4, 201, 216, 50, 84, 179, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130,
};
static const BYTE png_gray16[] = {
	137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 2, 0, 0, 0, 1, 16, 0, 0, 0,
	0, 129, 217, 252, 21, 0, 0, 0, 13, 73, 68, 65, 84, 120, 218, 99, 16, 50, 249, 255, 31, 0, 3, 230, 2, 69, 241, 28,
	132, 101, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130,
};
static const BYTE png_indexed[] = {
	137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 4, 0, 0, 0, 2, 8, 3, 0, 0,
	0, 72, 118, 141, 81, 0, 0, 0, 12, 80, 76, 84, 69, 255, 0, 0, 0, 255, 0, 0, 0, 255, 16, 32, 48, 84, 197, 241,
	154, 0, 0, 0, 18, 73, 68, 65, 84, 120, 218, 99, 96, 96, 100, 98, 102, 96, 102, 98, 100, 0, 0, 0, 70, 0, 13, 164,
	0, 89, 123, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130,
};
static const BYTE bmp24[] = {
	66, 77, 78, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 4, 0, 0, 0, 2, 0, 0, 0, 1, 0,
	24, 0, 0, 0, 0, 0, 24, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	255, 0, 255, 0, 255, 0, 0, 48, 32, 16, 16, 32, 48, 0, 0, 255, 0, 255, 0, 255, 0, 0,
};
static const BYTE bmp32[] = {
	66, 77, 62, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 1, 0,
	32, 0, 0, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2,
	3, 4, 5, 6, 7, 8,
};
static const BYTE bmp16[] = {
	66, 77, 58, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 1, 0,
	16, 0, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 31, 124,
	224, 3,
};
static const BYTE bmp565[] = {
	66, 77, 70, 0, 0, 0, 0, 0, 0, 0, 66, 0, 0, 0, 40, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 1, 0,
	16, 0, 3, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 248,
	0, 0, 224, 7, 0, 0, 31, 0, 0, 0, 31, 248, 224, 7,
};
static const BYTE bmp8[] = {
	66, 77, 70, 0, 0, 0, 0, 0, 0, 0, 66, 0, 0, 0, 40, 0, 0, 0, 4, 0, 0, 0, 1, 0, 0, 0, 1, 0,
	8, 0, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 1, 2,
	3, 0, 4, 5, 6, 0, 7, 8, 9, 0, 0, 1, 2, 1,
};
static const BYTE gif[] = {
	71, 73, 70, 56, 57, 97, 2, 0, 1, 0, 128, 0, 0, 255, 0, 0, 0, 0, 255, 44, 0, 0, 0, 0, 2, 0, 1, 0,
	0, 2, 2, 68, 10, 0, 59,
};
static const BYTE tiff[] = {
	73, 73, 42, 0, 8, 0, 0, 0, 9, 0, 0, 1, 3, 0, 1, 0, 0, 0, 2, 0, 0, 0, 1, 1, 3, 0, 1, 0,
	0, 0, 1, 0, 0, 0, 2, 1, 3, 0, 3, 0, 0, 0, 122, 0, 0, 0, 3, 1, 3, 0, 1, 0, 0, 0, 1, 0,
	0, 0, 6, 1, 3, 0, 1, 0, 0, 0, 2, 0, 0, 0, 17, 1, 4, 0, 1, 0, 0, 0, 128, 0, 0, 0, 21, 1,
	3, 0, 1, 0, 0, 0, 3, 0, 0, 0, 22, 1, 3, 0, 1, 0, 0, 0, 1, 0, 0, 0, 23, 1, 4, 0, 1, 0,
	0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 8, 0, 8, 0, 8, 0, 255, 0, 0, 0, 0, 255,
};

static device_type *device;
#if DIRECT3D == 11
static ID3D11DeviceContext *context;
#define WITH_CONTEXT context,
#else
#define WITH_CONTEXT
#endif

/* A copy of a texture's level the processor can read. */
static BOOL read_level(resource_type *resource, UINT level, UINT element, BYTE *out, UINT *row, UINT *size)
{
	D3D(RESOURCE_DIMENSION) kind;
	D3D(TEXTURE2D_DESC) flat;
	D3D(TEXTURE3D_DESC) deep;
	resource_type *copy = NULL;
	UINT levels, slices = 1;
	CALL(resource, GetType, &kind);
	if (kind == 3) {
		CALL((DEVICE_KIND(Texture2D) *)resource, GetDesc, &flat);
		levels = flat.MipLevels;
		flat.Usage = 3;
		flat.BindFlags = flat.MiscFlags = 0;
		flat.CPUAccessFlags = 0x20000;
		CALL(device, CreateTexture2D, &flat, NULL, (DEVICE_KIND(Texture2D) **)&copy);
	} else {
		CALL((DEVICE_KIND(Texture3D) *)resource, GetDesc, &deep);
		levels = deep.MipLevels;
		slices = deep.Depth >> level ? deep.Depth >> level : 1;
		deep.Usage = 3;
		deep.BindFlags = deep.MiscFlags = 0;
		deep.CPUAccessFlags = 0x20000;
		CALL(device, CreateTexture3D, &deep, NULL, (DEVICE_KIND(Texture3D) **)&copy);
	}
	if (!copy)
		return FALSE;
	const UINT which = level + element * levels;
#if DIRECT3D == 11
	D3D11_MAPPED_SUBRESOURCE mapped;
	CALL(context, CopyResource, copy, resource);
	if (FAILED(CALL(context, Map, copy, which, D3D11_MAP_READ, 0, &mapped)))
		return FALSE;
	const BYTE *const from = mapped.pData;
	const UINT pitch = mapped.RowPitch, slice = mapped.DepthPitch;
#else
	const BYTE *from;
	UINT pitch, slice = 0;
	CALL(device, CopyResource, copy, resource);
	if (kind == 3) {
		D3D10_MAPPED_TEXTURE2D mapped;
		if (FAILED(CALL((ID3D10Texture2D *)copy, Map, which, D3D10_MAP_READ, 0, &mapped)))
			return FALSE;
		from = mapped.pData;
		pitch = mapped.RowPitch;
	} else {
		D3D10_MAPPED_TEXTURE3D mapped;
		if (FAILED(CALL((ID3D10Texture3D *)copy, Map, which, D3D10_MAP_READ, 0, &mapped)))
			return FALSE;
		from = mapped.pData;
		pitch = mapped.RowPitch;
		slice = mapped.DepthPitch;
	}
#endif
	const UINT rows = *size / *row;
	*size = 0;
	for (UINT z = 0; z < slices; ++z)
		for (UINT y = 0; y < rows; ++y, *size += *row)
			CopyMemory(out + *size, from + z * slice + y * pitch, *row);
	CALL(copy, Release);
	return TRUE;
}

/* How many bytes a row takes and how many rows there are. */
static void sizes_of(DXGI_FORMAT format, UINT width, UINT height, UINT *row, UINT *size)
{
	UINT bytes = 4, rows = height;
	switch (format) {
	case DXGI_FORMAT_R32G32B32A32_FLOAT: bytes = 16; break;
	case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_SNORM: case DXGI_FORMAT_R32G32_FLOAT: bytes = 8; break;
	case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_A8_UNORM: case DXGI_FORMAT_R8_UINT: bytes = 1; break;
	case DXGI_FORMAT_R8G8_UNORM: case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_B5G6R5_UNORM: case DXGI_FORMAT_B5G5R5A1_UNORM: case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R8G8_SNORM: bytes = 2; break;
	default: break;
	}
	*row = width * bytes;
	if (format >= DXGI_FORMAT_BC1_TYPELESS && format <= DXGI_FORMAT_BC5_SNORM) {
		*row = (width + 3) / 4 * (format <= DXGI_FORMAT_BC1_UNORM_SRGB || (format >= DXGI_FORMAT_BC4_TYPELESS && format <= DXGI_FORMAT_BC4_SNORM) ? 8 : 16);
		rows = (height + 3) / 4;
	}
	*size = *row * rows;
}

static void show_bytes(const BYTE *bytes, UINT row, UINT size)
{
	if (size > 256) {
		UINT sum = 0;
		for (UINT index = 0; index < size; ++index)
			sum = sum * 31 + bytes[index];
		note(" sum %x", sum);
		size = 32;
	}
	for (UINT index = 0; index < size; ++index)
		note("%s%02x", index % row ? "" : " ", bytes[index]);
}

/* A texture's description and what it holds. */
static void show_texture(resource_type *resource, BOOL pixels)
{
	static BYTE bytes[1 << 18];
	D3D(RESOURCE_DIMENSION) kind;
	UINT width, height, levels, elements = 1, row, size;
	DXGI_FORMAT format;
	CALL(resource, GetType, &kind);
	if (kind == 3) {
		D3D(TEXTURE2D_DESC) flat;
		CALL((DEVICE_KIND(Texture2D) *)resource, GetDesc, &flat);
		note(" = 2D %dx%d mips %d array %d format %d samples %d usage %d bind %x cpu %x misc %x", flat.Width, flat.Height, flat.MipLevels, flat.ArraySize,
			flat.Format, flat.SampleDesc.Count, flat.Usage, flat.BindFlags, flat.CPUAccessFlags, flat.MiscFlags);
		width = flat.Width, height = flat.Height, levels = flat.MipLevels, elements = flat.ArraySize, format = flat.Format;
	} else if (kind == 4) {
		D3D(TEXTURE3D_DESC) deep;
		CALL((DEVICE_KIND(Texture3D) *)resource, GetDesc, &deep);
		note(" = 3D %dx%dx%d mips %d format %d usage %d bind %x cpu %x misc %x", deep.Width, deep.Height, deep.Depth, deep.MipLevels, deep.Format, deep.Usage,
			deep.BindFlags, deep.CPUAccessFlags, deep.MiscFlags);
		width = deep.Width, height = deep.Height, levels = deep.MipLevels, format = deep.Format;
	} else {
		note(" = dimension %d", kind);
		return;
	}
	for (UINT element = 0; pixels && element < elements; ++element)
		for (UINT level = 0; level < levels; ++level) {
			sizes_of(format, width >> level ? width >> level : 1, height >> level ? height >> level : 1, &row, &size);
			note(" |%d.%d", element, level);
			if (read_level(resource, level, element, bytes, &row, &size))
				show_bytes(bytes, row, size);
			else
				note(" unread");
		}
}

static void show_info(const image_info *info)
{
	note(" %dx%dx%d array %d mips %d misc %x format %d dimension %d kind %d", info->Width, info->Height, info->Depth, info->ArraySize, info->MipLevels,
		info->MiscFlags, info->Format, info->ResourceDimension, info->ImageFileFormat);
}

static void image(const char *name, const void *data, UINT size)
{
	image_info info;
	resource_type *texture = NULL;
	HRESULT extra = 0x1234;
	FillMemory(&info, sizeof info, 0xcc);
	HRESULT result = D3DX(GetImageInfoFromMemory)(data, size, NULL, &info, &extra);
	note("%s: %x %x", name, result, extra);
	if (SUCCEEDED(result))
		show_info(&info);
	extra = 0x1234;
	result = D3DX(CreateTextureFromMemory)(device, data, size, NULL, NULL, &texture, &extra);
	note(" | %x %x", result, extra);
	if (texture) {
		show_texture(texture, TRUE);
		CALL(texture, Release);
	}
	note("\n");
}

/* DDS files made here. */
static BYTE file[1 << 16];

static UINT dds(UINT width, UINT height, UINT depth, UINT levels, UINT caps2, UINT flags, UINT fourcc, UINT bits, UINT red, UINT green, UINT blue, UINT alpha,
	UINT bytes)
{
	const DWORD header[32] = {0x20534444, 124, 0x1007 | (levels ? 0x20000 : 0) | (depth ? 0x800000 : 0), height, width, 0, depth, levels, 0, 0, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 32, flags, fourcc, bits, red, green, blue, alpha, 0x1000 | (levels > 1 ? 0x400008 : 0), caps2, 0, 0, 0};
	CopyMemory(file, header, sizeof header);
	for (UINT index = 0; index < bytes; ++index)
		file[128 + index] = (BYTE)(index * 37 + 11);
	return 128 + bytes;
}

/* The same with the later header. */
static UINT dds10(UINT width, UINT height, UINT depth, UINT levels, UINT format, UINT dimension, UINT misc, UINT array, UINT bytes)
{
	const DWORD more[5] = {format, dimension, misc, array, 0};
	dds(width, height, depth, levels, dimension == 4 ? 0x200000 : misc & 4 ? 0xfe00 : 0, 4, 0x30315844, 0, 0, 0, 0, 0, bytes + 20);
	CopyMemory(file + 128, more, sizeof more);
	for (UINT index = 0; index < bytes; ++index)
		file[148 + index] = (BYTE)(index * 37 + 11);
	return 148 + bytes;
}
