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

static void images(void)
{
	char name[64];
	image("png alpha", png_alpha, sizeof png_alpha);
	image("png plain", png_plain, sizeof png_plain);
	image("png gray", png_gray, sizeof png_gray);
	image("png deep", png_deep, sizeof png_deep);
	image("png gray16", png_gray16, sizeof png_gray16);
	image("png indexed", png_indexed, sizeof png_indexed);
	image("bmp24", bmp24, sizeof bmp24);
	image("bmp32", bmp32, sizeof bmp32);
	image("bmp16", bmp16, sizeof bmp16);
	image("bmp565", bmp565, sizeof bmp565);
	image("bmp8", bmp8, sizeof bmp8);
	image("bare bmp24", bmp24 + 14, sizeof bmp24 - 14);
	image("gif", gif, sizeof gif);
	image("tiff", tiff, sizeof tiff);
	image("nothing", "nothing of an image is in here at all", 37);
	image("short", png_alpha, 20);
	image("P6", "P6 2 1 255\nabcdef", 17);
	image("empty", png_alpha, 0);
	image("null", NULL, 10);
	static const struct { const char *name; UINT flags, fourcc, bits, red, green, blue, alpha, bytes; } old[] = {
		{"A8R8G8B8", 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 4}, {"X8R8G8B8", 0x40, 0, 32, 0xff0000, 0xff00, 0xff, 0, 4},
		{"A8B8G8R8", 0x41, 0, 32, 0xff, 0xff00, 0xff0000, 0xff000000, 4}, {"X8B8G8R8", 0x40, 0, 32, 0xff, 0xff00, 0xff0000, 0, 4},
		{"R8G8B8", 0x40, 0, 24, 0xff0000, 0xff00, 0xff, 0, 3}, {"R5G6B5", 0x40, 0, 16, 0xf800, 0x7e0, 0x1f, 0, 2},
		{"A1R5G5B5", 0x41, 0, 16, 0x7c00, 0x3e0, 0x1f, 0x8000, 2}, {"X1R5G5B5", 0x40, 0, 16, 0x7c00, 0x3e0, 0x1f, 0, 2},
		{"A4R4G4B4", 0x41, 0, 16, 0xf00, 0xf0, 0xf, 0xf000, 2}, {"X4R4G4B4", 0x40, 0, 16, 0xf00, 0xf0, 0xf, 0, 2},
		{"R3G3B2", 0x40, 0, 8, 0xe0, 0x1c, 3, 0, 1}, {"A8R3G3B2", 0x41, 0, 16, 0xe0, 0x1c, 3, 0xff00, 2},
		{"A2B10G10R10", 0x41, 0, 32, 0x3ff, 0xffc00, 0x3ff00000, 0xc0000000, 4}, {"A2R10G10B10", 0x41, 0, 32, 0x3ff00000, 0xffc00, 0x3ff, 0xc0000000, 4},
		{"G16R16", 0x40, 0, 32, 0xffff, 0xffff0000, 0, 0, 4}, {"A8", 2, 0, 8, 0, 0, 0, 0xff, 1}, {"L8", 0x20000, 0, 8, 0xff, 0, 0, 0, 1},
		{"L16", 0x20000, 0, 16, 0xffff, 0, 0, 0, 2}, {"A8L8", 0x20001, 0, 16, 0xff, 0, 0, 0xff00, 2}, {"A4L4", 0x20001, 0, 8, 0xf, 0, 0, 0xf0, 1},
		{"V8U8", 0x80000, 0, 16, 0xff, 0xff00, 0, 0, 2}, {"Q8W8V8U8", 0x80000, 0, 32, 0xff, 0xff00, 0xff0000, 0xff000000, 4},
		{"V16U16", 0x80000, 0, 32, 0xffff, 0xffff0000, 0, 0, 4}, {"L6V5U5", 0x80000, 0, 16, 0x1f, 0x3e0, 0xfc00, 0, 2},
		{"X8L8V8U8", 0x80000, 0, 32, 0xff, 0xff00, 0xff0000, 0, 4}, {"A2W10V10U10", 0x80000, 0, 32, 0x3ff, 0xffc00, 0x3ff00000, 0xc0000000, 4},
		{"R16F", 4, 111, 0, 0, 0, 0, 0, 2}, {"G16R16F", 4, 112, 0, 0, 0, 0, 0, 4}, {"A16B16G16R16F", 4, 113, 0, 0, 0, 0, 0, 8},
		{"R32F", 4, 114, 0, 0, 0, 0, 0, 4}, {"G32R32F", 4, 115, 0, 0, 0, 0, 0, 8}, {"A32B32G32R32F", 4, 116, 0, 0, 0, 0, 0, 16},
		{"A16B16G16R16", 4, 36, 0, 0, 0, 0, 0, 8}, {"Q16W16V16U16", 4, 110, 0, 0, 0, 0, 0, 8}, {"UYVY", 4, 0x59565955, 0, 0, 0, 0, 0, 2},
		{"YUY2", 4, 0x32595559, 0, 0, 0, 0, 0, 2}, {"RGBG", 4, 0x47424752, 0, 0, 0, 0, 0, 2}, {"GRGB", 4, 0x42475247, 0, 0, 0, 0, 0, 2}};
	for (int index = 0; index < LENGTH(old); ++index) {
		wsprintfA(name, "dds %s", old[index].name);
		image(name, file, dds(4, 2, 0, 1, 0, old[index].flags, old[index].fourcc, old[index].bits, old[index].red, old[index].green, old[index].blue,
			old[index].alpha, 8 * old[index].bytes));
	}
	image("dds P8", file, dds(4, 2, 0, 1, 0, 0x20, 0, 8, 0, 0, 0, 0, 1024 + 8));
	static const DWORD blocks[] = {0x31545844, 0x32545844, 0x33545844, 0x34545844, 0x35545844, 0x31495441, 0x32495441, 0x55344342, 0x53344342, 0x55354342, 0x53354342};
	for (int index = 0; index < LENGTH(blocks); ++index) {
		wsprintfA(name, "dds block %x", blocks[index]);
		image(name, file, dds(8, 4, 0, 1, 0, 4, blocks[index], 0, 0, 0, 0, 0, 32));
	}
	image("dds two levels", file, dds(4, 4, 0, 2, 0, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 80));
	image("dds no levels", file, dds(4, 4, 0, 0, 0, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 64));
	image("dds cut", file, dds(4, 4, 0, 1, 0, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 40));
	image("dds cut level", file, dds(4, 4, 0, 3, 0, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 80));
	image("dds cube", file, dds(2, 2, 0, 1, 0xfe00, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 96));
	image("dds some faces", file, dds(2, 2, 0, 1, 0x600, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 96));
	image("dds volume", file, dds(2, 2, 2, 2, 0x200000, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 36));
	static const BYTE later[] = {2, 10, 11, 13, 16, 24, 25, 26, 28, 29, 30, 31, 34, 35, 41, 49, 50, 51, 54, 56, 61, 62, 65, 67, 68, 69, 71, 72, 74, 77, 80, 81, 83, 84,
		85, 86, 87, 88, 91, 93, 95, 96, 98, 99};
	for (int index = 0; index < LENGTH(later); ++index) {
		wsprintfA(name, "dds10 %d", later[index]);
		image(name, file, dds10(4, 4, 0, 1, later[index], 3, 0, 1, 256));
	}
	image("dds10 array", file, dds10(2, 2, 0, 2, 28, 3, 0, 3, 60));
	image("dds10 cube", file, dds10(2, 2, 0, 1, 28, 3, 4, 1, 96));
	image("dds10 cubes", file, dds10(2, 2, 0, 1, 28, 3, 4, 2, 192));
	image("dds10 volume", file, dds10(2, 2, 2, 1, 28, 4, 0, 1, 32));
	image("dds10 line", file, dds10(4, 1, 0, 1, 28, 2, 0, 1, 16));
	image("dds10 unknown", file, dds10(4, 4, 0, 1, 0, 3, 0, 1, 64));
	static const BYTE targa[18 + 8] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 32, 0x20, 1, 2, 3, 4, 5, 6, 7, 8};
	image("targa", targa, sizeof targa);
	image("radiance", "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\nabcdefgh", 53);
}

/* Loading with wishes. */
static void loads(void)
{
	static const image_load_info usual = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL};
	static const struct { const char *name; int place; UINT value, second; } wishes[] = {
		{"as usual", 0, -1}, {"width 8", 0, 8}, {"width 3", 0, 3}, {"width file", 0, -3}, {"width 0", 0, 0}, {"height 8", 1, 8}, {"depth 2", 2, 2}, {"first 1", 3, 1}, {"levels 1", 4, 1}, {"levels 2", 4, 2},
		{"levels 9", 4, 9}, {"levels file", 4, -3}, {"levels 0", 4, 0}, {"dynamic", 5, 2}, {"immutable", 5, 1}, {"staging", 5, 3}, {"usage 9", 5, 9}, {"target", 6, 0x28}, {"bind 0", 6, 0},
		{"unordered", 6, 0x80}, {"depth", 6, 0x40}, {"cpu read", 7, 0x20000}, {"cpu write", 7, 0x10000}, {"misc generate", 8, 1}, {"misc cube", 8, 4}, {"format rgba", 9, 28}, {"format srgb", 9, 29}, {"format bgra", 9, 87},
		{"format bc1", 9, 71}, {"format bc2", 9, 74}, {"format bc3", 9, 77}, {"format bc4", 9, 80}, {"format bc5", 9, 83}, {"format bc7", 9, 98}, {"format r8", 9, 61}, {"format a8", 9, 65}, {"format rg8", 9, 49}, {"format 565", 9, 85}, {"format half", 9, 10},
		{"format float", 9, 2}, {"format snorm", 9, 31}, {"format uint", 9, 30}, {"format 11", 9, 26}, {"format shared", 9, 67}, {"format typeless", 9, 27}, {"format 10", 9, 24}, {"format r16", 9, 56}, {"format file", 9, -3},
		{"filter none", 10, 1, 8}, {"filter point", 10, 2, 8}, {"filter linear", 10, 3, 8}, {"filter triangle", 10, 4, 8}, {"filter box", 10, 5, 8}, {"filter 9", 10, 9, 8}, {"filter 0", 10, 0, 8},
		{"filter in", 10, 0x200004, 8}, {"filter out", 10, 0x400004, 8}, {"filter both", 10, 0x600004, 8}, {"filter mirror", 10, 0x70004, 8}, {"filter dither", 10, 0x80004, 8},
		{"levels none", 11, 1}, {"levels point", 11, 2}, {"levels linear", 11, 3}, {"levels triangle", 11, 4}, {"levels box", 11, 5}, {"levels wrong", 11, 7}, {"levels srgb", 11, 0x600005}};
	for (int index = 0; index < LENGTH(wishes); ++index) {
		image_load_info load = usual;
		image_info info;
		resource_type *texture = NULL;
		FillMemory(&info, sizeof info, 0xcc);
		load.pSrcInfo = &info;
		((UINT *)&load)[wishes[index].place] = wishes[index].value;
		if (wishes[index].second)
			load.Width = wishes[index].second;
		if (wishes[index].place == 7)
			load.Usage = wishes[index].value == 0x20000 ? 3 : 2, load.BindFlags = wishes[index].value == 0x20000 ? 0 : 8, load.MipLevels = 1;
		if (wishes[index].place == 8 && wishes[index].value == 1)
			load.BindFlags = 0x28;
		if (wishes[index].place == 5 && wishes[index].value == 3)
			load.BindFlags = 0;
		const HRESULT result = D3DX(CreateTextureFromMemory)(device, png_alpha, sizeof png_alpha, &load, NULL, &texture, NULL);
		note("load %s: %x info %d", wishes[index].name, result, info.Width);
		if (texture) {
			show_texture(texture, TRUE);
			CALL(texture, Release);
		}
		note("\n");
	}
	view_type *view = NULL;
	HRESULT extra = 0x1234;
	HRESULT result = D3DX(CreateShaderResourceViewFromMemory)(device, file, dds(2, 2, 0, 1, 0xfe00, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 96), NULL, NULL,
		&view, &extra);
	note("view: %x %x", result, extra);
	if (view) {
		D3D(SHADER_RESOURCE_VIEW_DESC) shape;
		CALL(view, GetDesc, &shape);
		note(" format %d dimension %d first %d levels %d", shape.Format, shape.ViewDimension, shape.TextureCube.MostDetailedMip, shape.TextureCube.MipLevels);
		CALL(view, Release);
	}
	image_load_info load = usual;
	resource_type *texture = NULL;
	load.BindFlags = 0x20;
	result = D3DX(CreateShaderResourceViewFromMemory)(device, png_alpha, sizeof png_alpha, &load, NULL, &view, &extra);
	note(" | target only %x %x\n", result, extra);
	load = usual;
	load.FirstMipLevel = 1;
	result = D3DX(CreateTextureFromMemory)(device, file, dds(4, 4, 0, 3, 0, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000, 84), &load, NULL, &texture, &extra);
	note("later level: %x", result);
	if (texture)
		show_texture(texture, TRUE);
	note("\n");
	load = usual;
	load.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	load.MipLevels = 1;
	result = D3DX(CreateTextureFromMemory)(device, file, dds(4, 4, 0, 1, 0, 4, 0x31545844, 0, 0, 0, 0, 0, 8), &load, NULL, &texture, &extra);
	note("unpacked: %x", result);
	if (SUCCEEDED(result))
		show_texture(texture, TRUE);
	note("\n");
}

static DEVICE_KIND(Texture2D) *flat_texture(UINT width, UINT height, UINT levels, UINT array, DXGI_FORMAT format, UINT usage, UINT bind, UINT misc)
{
	static BYTE bytes[1 << 16];
	D3D(SUBRESOURCE_DATA) data[64];
	UINT row, size, at = 0;
	const D3D(TEXTURE2D_DESC) shape = {width, height, levels, array, format, {1, 0}, usage, bind, usage == 3 ? 0x30000 : usage == 2 ? 0x10000 : 0, misc};
	DEVICE_KIND(Texture2D) *made = NULL;
	for (UINT index = 0; index < sizeof bytes; ++index)
		bytes[index] = (BYTE)(index * 37 + 11 + index / 7);
	for (UINT element = 0; element < array; ++element)
		for (UINT level = 0; level < levels; ++level) {
			sizes_of(format, width >> level ? width >> level : 1, height >> level ? height >> level : 1, &row, &size);
			data[element * levels + level].pSysMem = bytes + at;
			data[element * levels + level].SysMemPitch = row;
			data[element * levels + level].SysMemSlicePitch = size;
			at += size;
		}
	const HRESULT result = CALL(device, CreateTexture2D, &shape, usage == 2 ? NULL : data, &made);
	if (FAILED(result))
		note("(texture %x)", result);
	return made;
}

static void between(void)
{
	static const texture_load_info usual = {NULL, NULL, 0, 0, -1, 0, 0, -1, -1, -1};
	D3D(BOX) source = {1, 0, 0, 3, 2, 1}, target = {0, 1, 0, 4, 4, 1};
	DEVICE_KIND(Texture2D) *const from = flat_texture(4, 4, 3, 2, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, 0);
	struct { const char *name; texture_load_info load; UINT width, levels, format; } tries[] = {
		{"as usual", usual, 4, 3, 28}, {"smaller", usual, 2, 2, 28}, {"larger", usual, 8, 4, 28}, {"other format", usual, 4, 3, 10}, {"blocks", usual, 4, 3, 71},
		{"boxes", {&source, &target, 0, 0, 1, 0, 0, 1, -1, -1}, 4, 3, 28}, {"levels", {NULL, NULL, 1, 0, 1, 1, 0, 1, 2, 1}, 2, 1, 28},
		{"one level", {NULL, NULL, 0, 0, 1, 0, 0, 1, 1, 1}, 4, 3, 28}, {"no such level", {NULL, NULL, 7, 0, 1, 0, 0, 1, 1, 1}, 4, 3, 28},
		{"no such element", {NULL, NULL, 0, 0, 1, 5, 0, 1, 1, 1}, 4, 3, 28}, {"zero", {NULL, NULL, 0, 0, 0, 0, 0, 0, 0, 0}, 4, 3, 28}};
	for (int index = 0; index < LENGTH(tries); ++index) {
		DEVICE_KIND(Texture2D) *const to = flat_texture(tries[index].width, tries[index].width, tries[index].levels, 2, tries[index].format, 0, 8, 0);
		const HRESULT result = D3DX(LoadTextureFromTexture)(WITH_CONTEXT (resource_type *)from, &tries[index].load, (resource_type *)to);
		note("between %s: %x", tries[index].name, result);
		if (to) {
			show_texture((resource_type *)to, TRUE);
			CALL(to, Release);
		}
		note("\n");
	}
	DEVICE_KIND(Texture2D) *to = flat_texture(4, 4, 3, 2, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, 0);
	note("without wishes %x\n", D3DX(LoadTextureFromTexture)(WITH_CONTEXT (resource_type *)from, NULL, (resource_type *)to));
	static const struct { UINT level, filter, usage, bind, misc; } filters[] = {{0, -1, 0, 8}, {1, -1, 0, 8}, {0, 2, 0, 8}, {0, 3, 0, 8}, {0, 4, 0, 8}, {0, 5, 0, 8},
		{0, 1, 0, 8}, {0, 0, 0, 8}, {0, 9, 0, 8}, {2, 5, 0, 8}, {3, 5, 0, 8}, {-1, 5, 0, 8}, {0, 5, 3, 0}, {0, 5, 1, 8}, {0, -1, 0, 0x28, 1}, {0, 0x600005, 0, 8}, {0, 0x70004, 0, 8}};
	for (int index = 0; index < LENGTH(filters); ++index) {
		to = flat_texture(8, 4, 4, 1, DXGI_FORMAT_R8G8B8A8_UNORM, filters[index].usage, filters[index].bind, filters[index].misc);
		const HRESULT result = D3DX(FilterTexture)(WITH_CONTEXT (resource_type *)to, filters[index].level, filters[index].filter);
		note("filter %d %x usage %d: %x", filters[index].level, filters[index].filter, filters[index].usage, result);
		show_texture((resource_type *)to, SUCCEEDED(result));
		note("\n");
		CALL(to, Release);
	}
	static const UINT ways[] = {0, 0x10000, 0x20000, 0x80000, 0x100000};
	for (int way = 0; way < LENGTH(ways); ++way) {
		BYTE heights[8 * 8 * 4], read = 7;
		const D3D(SUBRESOURCE_DATA) data = {heights, 32, 0};
		const D3D(TEXTURE2D_DESC) shape = {8, 8, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, 0, 8, 0, 0};
		DEVICE_KIND(Texture2D) *smooth = NULL;
		for (int index = 0; index < LENGTH(heights); ++index)
			heights[index] = 100 + (read = (BYTE)(read * 5 + 3)) % 41;
		CALL(device, CreateTexture2D, &shape, &data, &smooth);
		to = flat_texture(8, 8, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, 0);
		note("slopes %x: %x", ways[way], D3DX(ComputeNormalMap)(WITH_CONTEXT smooth, ways[way], 1, 3, to));
		show_texture((resource_type *)to, TRUE);
		note("\n");
		CALL(to, Release);
		CALL(smooth, Release);
	}
	static const UINT normals[][3] = {{0, 16, 1}, {0, 1, 1}, {0, 2, 1}, {0, 4, 1}, {0, 8, 2}, {0x10000, 16, 1}, {0x20000, 16, 1}, {0x40000, 16, 1}, {0x80000, 16, 1}, {0x100000, 16, 1}, {0, 0, 1}, {0, 3, 1}, {0x100000, 8, 5}};
	DEVICE_KIND(Texture2D) *const height = flat_texture(4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, 0);
	for (int index = 0; index < LENGTH(normals); ++index) {
		to = flat_texture(4, 4, 1, 1, index % 2 ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_SNORM, 0, 8, 0);
		const HRESULT result = D3DX(ComputeNormalMap)(WITH_CONTEXT height, normals[index][0], normals[index][1], (float)normals[index][2], to);
		note("normals %x %x: %x", normals[index][0], normals[index][1], result);
		show_texture((resource_type *)to, SUCCEEDED(result));
		note("\n");
		CALL(to, Release);
	}
	DEVICE_KIND(Texture2D) *const cube = flat_texture(4, 4, 1, 6, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, 4);
	for (UINT order = 1; order < 8; ++order) {
		float values[3][36];
		FillMemory(values, sizeof values, 0);
		const HRESULT result = D3DX(SHProjectCubeMap)(WITH_CONTEXT order, cube, values[0], order == 3 ? NULL : values[1], values[2]);
		note("harmonics %d: %x", order, result);
		for (UINT index = 0; SUCCEEDED(result) && index < order * order; ++index)
			note(" %d,%d,%d", (int)(values[0][index] * 10000), (int)(values[1][index] * 10000), (int)(values[2][index] * 10000));
		note("\n");
	}
	note("harmonics of what is no cube %x\n", D3DX(SHProjectCubeMap)(WITH_CONTEXT 3, height, (float[36]){0}, NULL, NULL));
}

static void saves(void)
{
	static const DXGI_FORMAT formats[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB};
	static const int kinds[] = {0, 1, 2, 3, 4, 10, 11, 12, 13};
	for (int format = 0; format < LENGTH(formats); ++format)
		for (int kind = 0; kind < LENGTH(kinds); ++kind) {
			DEVICE_KIND(Texture2D) *const from = flat_texture(4, 4, 2, 1, formats[format], 0, 8, 0);
			ID3D10Blob *out = NULL;
			const HRESULT result = D3DX(SaveTextureToMemory)(WITH_CONTEXT (resource_type *)from, kinds[kind], &out, 0);
			note("save %d as %d: %x", formats[format], kinds[kind], result);
			if (out) {
				const BYTE *const bytes = CALL(out, GetBufferPointer);
				const UINT size = (UINT)CALL(out, GetBufferSize);
				if (kinds[kind] == 0 || kinds[kind] == 4) {
					note(" size %d", size);
					show_bytes(bytes, 256, size > 200 ? 200 : size);
				}
				image_info info;
				if (D3DX(GetImageInfoFromMemory)(bytes, size, NULL, &info, NULL) == S_OK)
					show_info(&info);
				CALL(out, Release);
			}
			note("\n");
			CALL(from, Release);
		}
	DEVICE_KIND(Texture2D) *const cube = flat_texture(2, 2, 2, 6, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, 4), *const pages = flat_texture(2, 2, 1, 3, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, 0);
	DEVICE_KIND(Texture2D) *const both[] = {cube, pages};
	for (int index = 0; index < 2; ++index)
		for (int flags = 0; flags < 2; ++flags) {
			ID3D10Blob *out = NULL;
			const HRESULT result = D3DX(SaveTextureToMemory)(WITH_CONTEXT (resource_type *)both[index], D3DX_DDS, &out, flags);
			note("save many %d %d: %x", index, flags, result);
			if (out) {
				note(" size %d", (int)CALL(out, GetBufferSize));
				show_bytes(CALL(out, GetBufferPointer), 256, 200);
			}
			note("\n");
		}
}

/* Formats brought to the common one, and every format a file can be saved in. */
static void more_formats(void)
{
	static const BYTE formats[] = {2, 6, 10, 11, 12, 13, 14, 16, 24, 25, 26, 28, 29, 30, 31, 32, 34, 35, 36, 37, 41, 42, 49, 50, 51, 52, 54, 56, 57, 58, 61, 62, 63, 64, 65, 67, 68, 69, 71, 72, 74,
		75, 77, 78, 80, 81, 83, 84, 87, 88, 91, 93, 95, 98};
	for (int index = 0; index < LENGTH(formats); ++index) {
		image_load_info load = {-1, -1, -1, -1, 1, -1, -1, -1, -1, 28, -1, -1, NULL};
		resource_type *texture = NULL;
		HRESULT result = D3DX(CreateTextureFromMemory)(device, file, dds10(4, 4, 0, 1, formats[index], 3, 0, 1, 256), &load, NULL, &texture, NULL);
		note("from %d: %x", formats[index], result);
		if (texture) {
			show_texture(texture, TRUE);
			CALL(texture, Release);
		}
		texture = NULL;
		result = D3DX(CreateTextureFromMemory)(device, file, dds10(4, 4, 0, 1, formats[index], 3, 0, 1, 256), &(image_load_info){-1, -1, -1, -1, 1, -1, -1, -1, -1, -3, -1, -1, NULL},
			NULL, &texture, NULL);
		if (texture) {
			ID3D10Blob *out = NULL;
			result = D3DX(SaveTextureToMemory)(WITH_CONTEXT texture, D3DX_DDS, &out, 0);
			note(" save %x", result);
			if (out)
				show_bytes((const BYTE *)CALL(out, GetBufferPointer) + 76, 256, 72);
			result = D3DX(SaveTextureToMemory)(WITH_CONTEXT texture, D3DX_PNG, &out, 0);
			note(" png %x", result);
			CALL(texture, Release);
		}
		note("\n");
	}
}

/* Work done elsewhere. */
typedef struct { data_loader loader; data_processor processor; HRESULT load, process, make; char *log; } worker;
static char logs[4][64];

static HRESULT WINAPI own_load(data_loader *self)
{
	lstrcatA(((worker *)self)->log, "l");
	return ((worker *)self)->load;
}

static HRESULT WINAPI own_open(data_loader *self, void **data, SIZE_T *size)
{
	lstrcatA(((worker *)self)->log, "d");
	*data = logs;
	*size = 5;
	return S_OK;
}

static HRESULT WINAPI own_leave(data_loader *self)
{
	lstrcatA(((worker *)self)->log, "x");
	return S_OK;
}

#define WORKER(self) ((worker *)((char *)(self) - offsetof(worker, processor)))
static HRESULT WINAPI own_process(data_processor *self, void *data, SIZE_T size)
{
	lstrcatA(WORKER(self)->log, data == logs && size == 5 ? "p" : "?");
	return WORKER(self)->process;
}

static HRESULT WINAPI own_make(data_processor *self, void **object)
{
	lstrcatA(WORKER(self)->log, "m");
	if (object)
		*object = logs;
	return WORKER(self)->make;
}

static HRESULT WINAPI own_end(data_processor *self)
{
	lstrcatA(WORKER(self)->log, "e");
	return S_OK;
}

static void elsewhere(void)
{
	static const data_loader_methods load_methods = {own_load, own_open, own_leave};
	static const data_processor_methods process_methods = {own_process, own_make, own_end};
	worker workers[4] = {{{&load_methods}, {&process_methods}, 0, 0, 0, logs[0]}, {{&load_methods}, {&process_methods}, 0x80004005, 0, 0, logs[1]},
		{{&load_methods}, {&process_methods}, 0, 0x80004005, 0, logs[2]}, {{&load_methods}, {&process_methods}, 0, 0, 0x80004005, logs[3]}};
	HRESULT results[4] = {1, 2, 3, 4};
	void *made[4] = {NULL};
	thread_pump *pump = NULL;
	UINT loading = 9, processing = 9, waiting = 9;
	HRESULT result = D3DX(CreateThreadPump)(1, 1, &pump);
	note("pump %x", result);
	if (!pump)
		return;
	for (int index = 0; index < 4; ++index)
		note(" %x", CALL(pump, AddWorkItem, &workers[index].loader, &workers[index].processor, &results[index], &made[index]));
	result = CALL(pump, WaitForAllItems);
	note(" waited %x left %d", result, CALL(pump, GetWorkItemCount));
	result = CALL(pump, GetQueueStatus, &loading, &processing, &waiting);
	note(" status %x %d %d %d", result, loading, processing, waiting);
	for (int index = 0; index < 4; ++index)
		note(" %s %x %d", logs[index], results[index], made[index] == logs);
	result = CALL(pump, ProcessDeviceWorkItems, 5);
	note(" none %x purge %x\n", result, CALL(pump, PurgeAllItems));
	image_info info = {0};
	resource_type *texture = NULL;
	HRESULT first = 1, second = 1;
	result = D3DX(GetImageInfoFromMemory)(png_alpha, sizeof png_alpha, pump, &info, &first);
	note("later %x", result);
	result = D3DX(CreateTextureFromMemory)(device, png_alpha, sizeof png_alpha, NULL, pump, &texture, &second);
	note(" %x", result);
	result = CALL(pump, WaitForAllItems);
	note(" waited %x %x %x %d", result, first, second, info.Width);
	if (texture)
		show_texture(texture, FALSE);
	note(" released %d\n", CALL(pump, Release));
	data_loader *loader = NULL;
	data_processor *processor = NULL;
	void *data = NULL;
	SIZE_T size = 0;
	result = D3DX(CreateAsyncMemoryLoader)(png_alpha, sizeof png_alpha, &loader);
	note("loader %x", result);
	note(" %x", CALL(loader, Load));
	result = CALL(loader, Decompress, &data, &size);
	note(" %x same %d size %d", result, data == png_alpha, (int)size);
	result = D3DX(CreateAsyncTextureInfoProcessor)(&info, &processor);
	note(" processor %x", result);
	info.Width = 0;
	note(" %x width %d", CALL(processor, Process, data, size), info.Width);
	data = &info;
	result = CALL(processor, CreateDeviceObject, &data);
	note(" %x %d", result, data == &info);
	result = CALL(processor, Destroy);
	note(" %x %x", result, CALL(loader, Destroy));
	result = D3DX(CreateAsyncTextureProcessor)(device, NULL, &processor);
	note(" texture %x", result);
	note(" %x", CALL(processor, Process, (void *)png_alpha, sizeof png_alpha));
	texture = NULL;
	result = CALL(processor, CreateDeviceObject, (void **)&texture);
	note(" %x %d", result, texture != NULL);
	note(" %x", CALL(processor, Destroy));
	result = D3DX(CreateAsyncFileLoaderW)(L"no such file", &loader);
	note(" file %x", result);
	if (result == S_OK)
		note(" %x %x", CALL(loader, Load), CALL(loader, Destroy));
	result = D3DX(CreateAsyncResourceLoaderW)(NULL, L"none", &loader);
	note(" resource %x\n", result);
}

static void files(void)
{
	HRESULT extra = 0x1234;
	image_info info = {0};
	resource_type *texture = NULL;
	DWORD done;
	HANDLE out = CreateFileW(L"d3dx-image.png", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(out, png_alpha, sizeof png_alpha, &done, NULL);
	CloseHandle(out);
	HRESULT result = D3DX(GetImageInfoFromFileW)(L"d3dx-image.png", NULL, &info, &extra);
	note("files: %x %x %d", result, extra, info.Width);
	result = D3DX(GetImageInfoFromFileA)("d3dx-image.png", NULL, &info, &extra);
	note(" | %x", result);
	result = D3DX(GetImageInfoFromFileW)(L"d3dx-missing.png", NULL, &info, &extra);
	note(" | missing %x %x", result, extra);
	result = D3DX(GetImageInfoFromFileW)(NULL, NULL, &info, &extra);
	note(" | null %x", result);
	result = D3DX(CreateTextureFromFileW)(device, L"d3dx-image.png", NULL, NULL, &texture, &extra);
	note(" | %x", result);
	result = D3DX(CreateTextureFromFileW)(device, L"d3dx-missing.png", NULL, NULL, &texture, &extra);
	note(" | %x %x", result, extra);
	result = D3DX(GetImageInfoFromResourceW)(NULL, L"none", NULL, &info, &extra);
	note(" | resource %x %x", result, extra);
	result = D3DX(CreateTextureFromResourceA)(device, NULL, "none", NULL, NULL, &texture, &extra);
	note(" %x", result);
	if (texture) {
		result = D3DX(SaveTextureToFileW)(WITH_CONTEXT texture, D3DX_DDS, L"d3dx-image.dds");
		note(" | save %x", result);
		result = D3DX(GetImageInfoFromFileW)(L"d3dx-image.dds", NULL, &info, NULL);
		note(" %x", result);
		show_info(&info);
	}
	DeleteFileW(L"d3dx-image.png");
	DeleteFileW(L"d3dx-image.dds");
	note("\n");
	static const char source[] = "#ifdef HALF\nfloat4 main() : SV_Target { return HALF; }\n#endif\n";
	static const shader_macro defines[] = {{"HALF", "0.5"}, {NULL, NULL}};
	ID3D10Blob *code = NULL, *errors = NULL;
	result = D3DX(CompileFromMemory)(source, sizeof source - 1, "name", defines, NULL, "main", "ps_4_0", 0, 0, NULL, &code, &errors, &extra);
	note("compile %x %x %d %d", result, extra, code != NULL, errors != NULL);
	code = NULL;
	result = D3DX(CompileFromMemory)(source, sizeof source - 1, "name", NULL, NULL, "main", "ps_4_0", 0, 0, NULL, &code, &errors, &extra);
	note(" | wrong %x %x %d %d", result, extra, code != NULL, errors != NULL);
	errors = NULL;
	result = D3DX(PreprocessShaderFromMemory)(source, sizeof source - 1, "name", defines, NULL, NULL, &code, &errors, &extra);
	note(" | text %x %d %d", result, code != NULL, errors != NULL);
	for (UINT version = 41; version < 45; ++version)
		note(" version %d", D3DX(CheckVersion)(DIRECT3D == 11 ? 7 : 29, version));
	note(" %d\n", D3DX(CheckVersion)(8, 43));
}

#ifdef __i386__
#define ENTRY __attribute__((force_align_arg_pointer))
#else
#define ENTRY
#endif

/* The device is the one without a card on Windows. */
#ifdef SHOW_LINES
#define KIND 5
#elif DIRECT3D == 11
#define KIND 1
#else
#define KIND 0
#endif

ENTRY void raven_entry(void)
{
	CoInitialize(NULL);
#if DIRECT3D == 11
	HRESULT result = D3D11CreateDevice(NULL, KIND, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context);
#else
	HRESULT (WINAPI *const create)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, D3D10_FEATURE_LEVEL1, UINT, ID3D10Device1 **) =
		(void *)GetProcAddress(LoadLibraryA("d3d10_1.dll"), "D3D10CreateDevice1");
	HRESULT result = create(NULL, KIND, NULL, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, (ID3D10Device1 **)&device);
#endif
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = LENGTH(answers);
#endif
	note("device %x\n", result);
	void (*const parts[])(void) = {images, loads, between, saves, more_formats, files, elsewhere};
	for (int index = 0; index < LENGTH(parts); ++index)
		parts[index]();
	measured_end();
}
