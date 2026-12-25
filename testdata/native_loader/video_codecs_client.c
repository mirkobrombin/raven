/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The codecs of Video for Windows that every program expects: what they draw from streams made here, which say everything their formats can, and
 * what comes back of a picture they pack. */
#include <windows.h>
#include <mmsystem.h>
#include <vfw.h>
#include "measured_lines.h"
#include "video_codecs_answers.inc"

#define CODE(text) (*(const DWORD *)(text))
typedef struct { BITMAPINFOHEADER h; DWORD colours[256]; } format;

static UINT seed;
static BYTE chance(void)
{
	seed = seed * 1103515245 + 12345;
	return (BYTE)(seed >> 16);
}

static BYTE source[70000], shown[400000], packed_now[70000], again[70000];

/* The sum of each line of a picture. */
static void lines(const BYTE *bits, int pitch, int height)
{
	for (int y = 0; y < height; ++y) {
		UINT sum = 2166136261u;
		for (int x = 0; x < pitch; ++x)
			sum = (sum ^ bits[y * pitch + x]) * 16777619u;
		note(" %x", sum);
	}
	note("\n");
}

static int pitch_of(int width, int bits) { return (width * bits + 31) / 32 * 4; }

static void set(format *of, int width, int height, int bits, DWORD compression)
{
	memset(of, 0, sizeof *of);
	of->h.biSize = sizeof of->h, of->h.biWidth = width, of->h.biHeight = height, of->h.biPlanes = 1, of->h.biBitCount = (WORD)bits, of->h.biCompression = compression;
	of->h.biSizeImage = pitch_of(width, bits) * (height < 0 ? -height : height);
	if (bits <= 8) {
		of->h.biClrUsed = 1 << bits;
		for (int index = 0; index < 1 << bits; ++index)
			of->colours[index] = (index & 0xe0) << 16 | (index & 0x1c) << 11 | (index & 3) << 6;
	} else if (compression == BI_BITFIELDS)
		of->colours[0] = 0xf800, of->colours[1] = 0x7e0, of->colours[2] = 0x1f;
}

#ifdef OWN_CODECS
static HIC open(const char *code)
{
	static const char *const libraries[][2] = {{"mrle", "msrle32.dll"}, {"msvc", "msvidc32.dll"}, {"cvid", "iccvid.dll"}, {"iyuv", "iyuv_32.dll"}, {"yvu9", "tsbyuv.dll"}, {"yuy2", "msyuv.dll"},
		{"uyvy", "msyuv.dll"}, {"yvyu", "msyuv.dll"}};
	for (int index = 0; index < 8; ++index)
		if (CODE(libraries[index][0]) == CODE(code)) {
			char path[MAX_PATH];
			wsprintfA(path, ".\\%s", libraries[index][1]);
			return ICOpenFunction(ICTYPE_VIDEO, CODE(code), ICMODE_QUERY, GetProcAddress(LoadLibraryA(path), "DriverProc"));
		}
	return NULL;
}
#else
static HIC open(const char *code) { return ICOpen(ICTYPE_VIDEO, CODE(code), ICMODE_QUERY); }
#endif
