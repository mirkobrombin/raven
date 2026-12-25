/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of d3dx9_43.dll share. The other versions of the library, d3dx9_24 to d3dx9_42, forward to it. */
#pragma once

#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0601
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <ole2.h>
#include <d3d9.h>
#include <d3dx9.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))
#define COUNT(array) (sizeof (array) / sizeof *(array))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

void *grow(void *block, size_t size);

/* The float functions are inline or absent in a 32-bit C runtime: the double ones are in both. */
static inline float sine(float value) { return (float)sin(value); }
static inline float cosine(float value) { return (float)cos(value); }

/* The compiler makes the float function of a double square root that is only kept as a float, so the processor is asked itself. */
static inline float root(float value)
{
	double result;
	__asm__("fsqrt" : "=t"(result) : "0"((double)value));
	return (float)result;
}

/* The orders of spherical harmonics the library works with. */
enum { SH_LOWEST = 2, SH_HIGHEST = 6, SH_VALUES = SH_HIGHEST * SH_HIGHEST };

/* Formats of pixels: how many bytes a block of them takes, and for the plain ones where each channel lies. */
enum pixel_kind { PIXEL_PLAIN, PIXEL_GRAY, PIXEL_INDEXED, PIXEL_HALF, PIXEL_FLOAT, PIXEL_PAIR, PIXEL_BLOCK, PIXEL_OPAQUE, PIXEL_INTEGER, PIXEL_SMALL_FLOATS,
	PIXEL_SHARED };

typedef struct {
	D3DFORMAT id;
	BYTE kind, bytes;          /* of a pixel, a pair of them or a block of four by four */
	BYTE bits[4], shifts[4];   /* alpha, red, green, blue */
	BYTE is_signed;            /* one bit for each channel, in the same order */
	BYTE empty;                /* the colors it does not have are none, rather than full */
} pixel_format;

/* The compressed formats of one and two channels, which Direct3D 9 knows by these names alone. */
#define NAMED_FORMAT(a, b, c, d) ((D3DFORMAT)((DWORD)(a) | (DWORD)(b) << 8 | (DWORD)(c) << 16 | (DWORD)(d) << 24))
#define FORMAT_BC4 NAMED_FORMAT('B', 'C', '4', 'U')
#define FORMAT_BC4_SIGNED NAMED_FORMAT('B', 'C', '4', 'S')
#define FORMAT_BC5 NAMED_FORMAT('B', 'C', '5', 'U')
#define FORMAT_BC5_SIGNED NAMED_FORMAT('B', 'C', '5', 'S')

/* A part of an image in memory: the whole image's bits and pitches, and the box the part takes. */
typedef struct {
	const pixel_format *format;
	BYTE *bits;
	UINT row_pitch, slice_pitch;
	UINT x, y, z, width, height, depth;
	UINT whole_width, whole_height;
	const PALETTEENTRY *palette;
} picture;

const pixel_format *format_of(D3DFORMAT id);
UINT row_bytes(const pixel_format *format, UINT width);
UINT row_count(const pixel_format *format, UINT height);
void read_pixels(const picture *from, UINT y, UINT z, D3DXVECTOR4 *out);
HRESULT copy_picture(const picture *to, const picture *from, DWORD filter, D3DCOLOR key);
void decode_block_row(D3DFORMAT id, const BYTE *block, UINT line, D3DXVECTOR4 out[4]);
void encode_block(D3DFORMAT id, const D3DXVECTOR4 pixels[16], BYTE *block);

HRESULT make_normals(const picture *from, DWORD flags, DWORD channel, float amplitude, const pixel_format *target, picture *made);
void face_direction(UINT face, float u, float v, D3DXVECTOR3 *out);
HRESULT project_cube(UINT order, const picture faces[6], float *red, float *green, float *blue);

/* An image file: what it says of itself, and its pixels, which are the file's own or were made from them. */
typedef struct {
	D3DXIMAGE_INFO info;
	const pixel_format *format;
	const BYTE *bits;
	size_t size;
	UINT row_pitch;            /* of the first level; the levels of a DDS file have none between rows */
	BYTE *made;
	PALETTEENTRY palette[256];
	BOOL indexed;
} image_file;
