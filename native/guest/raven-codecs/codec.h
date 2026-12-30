/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven's codecs of Video for Windows: what the driver of each library shares. */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <vfw.h>
#include <string.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))

typedef struct codec codec;

/* One opened codec. */
typedef struct {
	const codec *kind;
	DWORD quality;
	/* How the picture being packed is to look, which its call says. */
	DWORD asked;
	/* What a decoder remembers from one picture to the next. */
	void *memory;
} instance;

/* Where the pixels of a picture go: `line` bytes lead to the line above, and may be negative. */
typedef struct {
	BYTE *bits;
	LONG line, width, height;
	WORD depth;
	/* 16 bits with six of green. */
	BOOL green;
	/* Each pixel is a square of four. */
	BOOL twice;
} canvas;

struct codec {
	DWORD handler, flags, version;
	const WCHAR *name, *description;
	DWORD quality, key_rate;
	/* Whether the pictures of a format are this codec's. */
	BOOL (*reads)(const BITMAPINFOHEADER *in);
	/* Whether it draws them on what a format describes, whose size and depth are plain. */
	BOOL (*draws)(const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out);
	/* The depth it gives by itself, and the size of a side it cuts pictures to. */
	WORD (*depth)(const BITMAPINFOHEADER *in);
	LONG block;
	/* Whether it doubles them on 256 colours. */
	BOOL doubles;
	LRESULT (*begin)(instance *self, const BITMAPINFOHEADER *in);
	LRESULT (*draw)(instance *self, const BITMAPINFOHEADER *in, const BYTE *data, DWORD size, const canvas *to);
	/* The other direction, NULL for a codec that has none. */
	BOOL (*takes)(const BITMAPINFOHEADER *in);
	WORD (*packs)(const BITMAPINFOHEADER *in);
	DWORD packed;
	DWORD (*most)(LONG width, LONG height, WORD depth);
	DWORD (*pack)(instance *self, const BITMAPINFOHEADER *in, const BYTE *bits, const BYTE *before, WORD depth, BYTE *out);
};

extern const codec this_codec;

/* The bytes of a line of a bitmap. */
static inline LONG pitch_of(LONG width, WORD depth) { return ((width * depth + 31) >> 5) << 2; }
static inline LONG magnitude(LONG value) { return value < 0 ? -value : value; }
static inline BYTE clip(int value) { return value < 0 ? 0 : value > 255 ? 255 : (BYTE)value; }

/* Puts one pixel in the depth of the canvas; those of 8 bits get the nearest of the colours of `shared_colours`, mixed by place. */
void put_pixel(const canvas *to, LONG x, LONG y, int red, int green, int blue);
void shared_colours(RGBQUAD *out);
