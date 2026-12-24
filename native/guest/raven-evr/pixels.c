/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven evr component: turns the pictures of decoders into 32-bit colours, and scales them. */
#include "evr.h"

/* Writes one line of the picture as 32-bit colours. */
typedef void line_reader(const picture *from, UINT32 line, DWORD *to);

static BYTE clamp(int value) { return value < 0 ? 0 : value > 255 ? 255 : (BYTE)value; }

/* The usual fixed-point form of BT.601 and BT.709, for luma of 16 to 235. */
static DWORD colour(int y, int u, int v, BOOL high)
{
	const int light = 298 * (y - 16) + 128, blue = u - 128, red = v - 128;
	const int r = light + (high ? 459 : 409) * red;
	const int g = light - (high ? 55 : 100) * blue - (high ? 136 : 208) * red;
	const int b = light + (high ? 541 : 516) * blue;
	return 0xff000000u | (DWORD)clamp(r >> 8) << 16 | (DWORD)clamp(g >> 8) << 8 | clamp(b >> 8);
}

static void read_nv12(const picture *from, UINT32 line, DWORD *to)
{
	const BYTE *const light = from->bytes + (SIZE_T)line * from->stride;
	const BYTE *const chroma = from->bytes + (SIZE_T)(from->height + line / 2) * from->stride;
	UINT32 x;
	for (x = 0; x < from->width; ++x)
		to[x] = colour(light[x], chroma[x & ~1u], chroma[x | 1], from->high);
}

static void read_planes(const picture *from, UINT32 line, DWORD *to, BOOL red_first)
{
	const LONG half = from->stride / 2;
	const BYTE *const light = from->bytes + (SIZE_T)line * from->stride;
	const BYTE *const first = from->bytes + (SIZE_T)from->height * from->stride + (SIZE_T)(line / 2) * half;
	const BYTE *const second = first + (SIZE_T)((from->height + 1) / 2) * half;
	const BYTE *const blue = red_first ? second : first, *const red = red_first ? first : second;
	UINT32 x;
	for (x = 0; x < from->width; ++x)
		to[x] = colour(light[x], blue[x / 2], red[x / 2], from->high);
}

static void read_yv12(const picture *from, UINT32 line, DWORD *to) { read_planes(from, line, to, TRUE); }
static void read_i420(const picture *from, UINT32 line, DWORD *to) { read_planes(from, line, to, FALSE); }

/* Two pixels in four bytes, the light at the even or the odd ones. */
static void read_packed(const picture *from, UINT32 line, DWORD *to, UINT32 light, UINT32 chroma)
{
	const BYTE *const bytes = from->bytes + (LONG_PTR)line * from->stride;
	UINT32 x;
	for (x = 0; x < from->width; ++x) {
		const BYTE *const pair = bytes + (SIZE_T)(x / 2) * 4;
		to[x] = colour(pair[x % 2 * 2 + light], pair[chroma], pair[chroma + 2], from->high);
	}
}

static void read_yuy2(const picture *from, UINT32 line, DWORD *to) { read_packed(from, line, to, 0, 1); }
static void read_uyvy(const picture *from, UINT32 line, DWORD *to) { read_packed(from, line, to, 1, 0); }

static void read_rgb32(const picture *from, UINT32 line, DWORD *to)
{
	const DWORD *const pixels = (const DWORD *)(from->bytes + (LONG_PTR)line * from->stride);
	UINT32 x;
	for (x = 0; x < from->width; ++x)
		to[x] = pixels[x] | 0xff000000u;
}

static const struct {
	DWORD format;
	line_reader *read;
	/* The lines of all planes together, in halves of the height. */
	UINT32 halves;
} formats[] = {
	{D3DFMT_X8R8G8B8, read_rgb32, 2}, {D3DFMT_A8R8G8B8, read_rgb32, 2}, {MAKEFOURCC('N', 'V', '1', '2'), read_nv12, 3},
	{MAKEFOURCC('Y', 'V', '1', '2'), read_yv12, 3}, {MAKEFOURCC('I', '4', '2', '0'), read_i420, 3}, {MAKEFOURCC('I', 'Y', 'U', 'V'), read_i420, 3},
	{MAKEFOURCC('Y', 'U', 'Y', '2'), read_yuy2, 2}, {MAKEFOURCC('U', 'Y', 'V', 'Y'), read_uyvy, 2}
};

static int find(DWORD format)
{
	int index;
	for (index = 0; index < (int)ARRAYSIZE(formats); ++index)
		if (formats[index].format == format)
			return index;
	return -1;
}

BOOL picture_known(DWORD format) { return find(format) >= 0; }

SIZE_T picture_size(DWORD format, UINT32 height, LONG stride)
{
	const int index = find(format);
	return index < 0 ? 0 : (SIZE_T)(stride < 0 ? -stride : stride) * ((SIZE_T)(height + (formats[index].halves == 3)) / 2 * formats[index].halves +
		(formats[index].halves == 2 ? height % 2 : 0));
}
