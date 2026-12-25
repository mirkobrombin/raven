/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Pixels of every format read and written as four floats, and images brought to another format or size. Images are taken a row at a time,
 * so a large one needs room for a few rows only. */
#include "d3dx.h"

#define PLAIN(id, bytes, a, r, g, b, as, rs, gs, bs) {id, PIXEL_PLAIN, bytes, {a, r, g, b}, {as, rs, gs, bs}, 0}
static const pixel_format formats[] = {
	PLAIN(D3DFMT_A8R8G8B8, 4, 8, 8, 8, 8, 24, 16, 8, 0),
	PLAIN(D3DFMT_X8R8G8B8, 4, 0, 8, 8, 8, 0, 16, 8, 0),
	PLAIN(D3DFMT_A8B8G8R8, 4, 8, 8, 8, 8, 24, 0, 8, 16),
	PLAIN(D3DFMT_X8B8G8R8, 4, 0, 8, 8, 8, 0, 0, 8, 16),
	PLAIN(D3DFMT_R8G8B8, 3, 0, 8, 8, 8, 0, 16, 8, 0),
	PLAIN(D3DFMT_R5G6B5, 2, 0, 5, 6, 5, 0, 11, 5, 0),
	PLAIN(D3DFMT_X1R5G5B5, 2, 0, 5, 5, 5, 0, 10, 5, 0),
	PLAIN(D3DFMT_A1R5G5B5, 2, 1, 5, 5, 5, 15, 10, 5, 0),
	PLAIN(D3DFMT_A4R4G4B4, 2, 4, 4, 4, 4, 12, 8, 4, 0),
	PLAIN(D3DFMT_X4R4G4B4, 2, 0, 4, 4, 4, 0, 8, 4, 0),
	PLAIN(D3DFMT_R3G3B2, 1, 0, 3, 3, 2, 0, 5, 2, 0),
	PLAIN(D3DFMT_A8R3G3B2, 2, 8, 3, 3, 2, 8, 5, 2, 0),
	PLAIN(D3DFMT_A2R10G10B10, 4, 2, 10, 10, 10, 30, 20, 10, 0),
	PLAIN(D3DFMT_A2B10G10R10, 4, 2, 10, 10, 10, 30, 0, 10, 20),
	PLAIN(D3DFMT_A16B16G16R16, 8, 16, 16, 16, 16, 48, 0, 16, 32),
	PLAIN(D3DFMT_G16R16, 4, 0, 16, 16, 0, 0, 0, 16, 0),
	PLAIN(D3DFMT_A8, 1, 8, 0, 0, 0, 0, 0, 0, 0),
	{D3DFMT_L8, PIXEL_GRAY, 1, {0, 8}, {0, 0}, 0},
	{D3DFMT_L16, PIXEL_GRAY, 2, {0, 16}, {0, 0}, 0},
	{D3DFMT_A8L8, PIXEL_GRAY, 2, {8, 8}, {8, 0}, 0},
	{D3DFMT_A4L4, PIXEL_GRAY, 1, {4, 4}, {4, 0}, 0},
	{D3DFMT_P8, PIXEL_INDEXED, 1, {0}, {0}, 0},
	{D3DFMT_A8P8, PIXEL_INDEXED, 2, {8}, {8}, 0},
	/* Signed channels lie from the lowest bits up; the ones that hold lightness beside them take no sign. */
	{D3DFMT_V8U8, PIXEL_PLAIN, 2, {0, 8, 8, 0}, {0, 0, 8, 0}, 15},
	{D3DFMT_Q8W8V8U8, PIXEL_PLAIN, 4, {8, 8, 8, 8}, {24, 0, 8, 16}, 15},
	{D3DFMT_V16U16, PIXEL_PLAIN, 4, {0, 16, 16, 0}, {0, 0, 16, 0}, 15},
	{D3DFMT_Q16W16V16U16, PIXEL_PLAIN, 8, {16, 16, 16, 16}, {48, 0, 16, 32}, 15},
	{D3DFMT_A2W10V10U10, PIXEL_PLAIN, 4, {2, 10, 10, 10}, {30, 0, 10, 20}, 14},
	{D3DFMT_L6V5U5, PIXEL_PLAIN, 2, {0, 5, 5, 6}, {0, 0, 5, 10}, 6},
	{D3DFMT_X8L8V8U8, PIXEL_PLAIN, 4, {0, 8, 8, 8}, {0, 0, 8, 16}, 6},
	{D3DFMT_R16F, PIXEL_HALF, 2, {0, 16, 0, 0}, {0}, 0},
	{D3DFMT_G16R16F, PIXEL_HALF, 4, {0, 16, 16, 0}, {0}, 0},
	{D3DFMT_A16B16G16R16F, PIXEL_HALF, 8, {16, 16, 16, 16}, {0}, 0},
	{D3DFMT_R32F, PIXEL_FLOAT, 4, {0, 32, 0, 0}, {0}, 0},
	{D3DFMT_G32R32F, PIXEL_FLOAT, 8, {0, 32, 32, 0}, {0}, 0},
	{D3DFMT_A32B32G32R32F, PIXEL_FLOAT, 16, {32, 32, 32, 32}, {0}, 0},
	{D3DFMT_YUY2, PIXEL_PAIR, 4, {0}, {0}, 0},
	{D3DFMT_UYVY, PIXEL_PAIR, 4, {0}, {0}, 0},
	{D3DFMT_R8G8_B8G8, PIXEL_PAIR, 4, {0}, {0}, 0},
	{D3DFMT_G8R8_G8B8, PIXEL_PAIR, 4, {0}, {0}, 0},
	{D3DFMT_DXT1, PIXEL_BLOCK, 8, {0}, {0}, 0},
	{D3DFMT_DXT2, PIXEL_BLOCK, 16, {0}, {0}, 0},
	{D3DFMT_DXT3, PIXEL_BLOCK, 16, {0}, {0}, 0},
	{D3DFMT_DXT4, PIXEL_BLOCK, 16, {0}, {0}, 0},
	{D3DFMT_DXT5, PIXEL_BLOCK, 16, {0}, {0}, 0},
	/* Depth is copied as it is, never brought to another format. */
	{D3DFMT_D16, PIXEL_OPAQUE, 2, {0}, {0}, 0},
	{D3DFMT_D16_LOCKABLE, PIXEL_OPAQUE, 2, {0}, {0}, 0},
	{D3DFMT_D32, PIXEL_OPAQUE, 4, {0}, {0}, 0},
	{D3DFMT_D24S8, PIXEL_OPAQUE, 4, {0}, {0}, 0},
	{D3DFMT_D24X8, PIXEL_OPAQUE, 4, {0}, {0}, 0},
	{D3DFMT_D32F_LOCKABLE, PIXEL_OPAQUE, 4, {0}, {0}, 0},
};

const pixel_format *format_of(D3DFORMAT id)
{
	for (size_t index = 0; index < COUNT(formats); ++index)
		if (formats[index].id == id)
			return &formats[index];
	return NULL;
}

UINT row_bytes(const pixel_format *format, UINT width)
{
	const UINT across = format->kind == PIXEL_BLOCK ? 4 : format->kind == PIXEL_PAIR ? 2 : 1;
	return (width + across - 1) / across * format->bytes;
}

UINT row_count(const pixel_format *format, UINT height)
{
	return format->kind == PIXEL_BLOCK ? (height + 3) / 4 : height;
}

static float limited(float value, float low, float high)
{
	/* What is no number becomes the lowest one. */
	return value > low ? MIN(value, high) : low;
}

static UINT64 bytes_at(const BYTE *at, UINT count)
{
	UINT64 value = 0;
	for (UINT byte = 0; byte < count; ++byte)
		value |= (UINT64)at[byte] << (8 * byte);
	return value;
}
