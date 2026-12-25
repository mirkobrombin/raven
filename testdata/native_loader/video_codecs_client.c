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

/* What the codec says of itself and of a format. */
static HIC meet(const char *code, const format *in)
{
	const HIC codec = open(code);
	ICINFO about;
	DWORD number = 77;
	note("%s: %d", code, codec != NULL);
	if (!codec) {
		note("\n");
		return NULL;
	}
	note(" info %d", (int)ICGetInfo(codec, &about, sizeof about));
	note(" [%.4s] [%.4s] version %x of %x\n", (char *)&about.fccType, (char *)&about.fccHandler, about.dwVersion, about.dwVersionICM);
	note("quality %d", (int)ICSendMessage(codec, ICM_GETDEFAULTQUALITY, (DWORD_PTR)&number, 0));
	note(" %d", number);
	note(" key %d", (int)ICSendMessage(codec, ICM_GETDEFAULTKEYFRAMERATE, (DWORD_PTR)&number, 0));
	note(" %d\n", number);
	static format out;
	memset(&out, 0x55, sizeof out);
	note("format %d", (int)ICDecompressGetFormat(codec, in, &out));
	note(" %dx%d %d bits %d compression %x size %d colours %x %x\n", out.h.biWidth, out.h.biHeight, out.h.biPlanes, out.h.biBitCount, out.h.biCompression, out.h.biSizeImage, out.colours[1], out.colours[77]);
	static const struct { short bits, how, across, down; } ways[] = {{1, 0, 1, 1}, {4, 0, 1, 1}, {8, 0, 1, 1}, {16, 0, 1, 1}, {16, 3, 1, 1}, {24, 0, 1, 1}, {32, 0, 1, 1}, {32, 3, 1, 1},
		{8, 0, 1, -1}, {16, 0, 1, -1}, {24, 0, 1, -1}, {8, 0, 2, 2}, {24, 0, 2, 2}, {8, 0, 2, 1}, {16, 0, 1, 2}};
	note("query %d:", (int)ICDecompressQuery(codec, in, NULL));
	for (int index = 0; index < (int)ARRAYSIZE(ways); ++index) {
		set(&out, in->h.biWidth * ways[index].across, in->h.biHeight * ways[index].down, ways[index].bits, ways[index].how);
		note(" %d", (int)ICDecompressQuery(codec, in, &out));
	}
	set(&out, in->h.biWidth - 4, in->h.biHeight, 8, 0);
	note(" %d", (int)ICDecompressQuery(codec, in, &out));
	set(&out, in->h.biWidth, in->h.biHeight - 4, 24, 0);
	note(" %d\n", (int)ICDecompressQuery(codec, in, &out));
	return codec;
}

static void draw(HIC codec, format *in, int size, int bits, DWORD how, int direction, int times)
{
	static format out;
	set(&out, in->h.biWidth * times, in->h.biHeight * times * direction, bits, how);
	const int pitch = pitch_of(out.h.biWidth, bits), height = in->h.biHeight * times;
	in->h.biSizeImage = size;
	memset(shown, 0x11, sizeof shown);
	note("draw %d %d %d %d:", bits, how, direction, times);
	note(" %d", (int)ICDecompressBegin(codec, in, &out));
	note(" %d", (int)ICDecompress(codec, 0, &in->h, source, &out.h, shown));
	note(" %d", (int)ICDecompressEnd(codec));
	lines(shown, pitch, height);
}

static void runs(void)
{
	static const BYTE stream[] = {5, 0x21, 0, 5, 1, 2, 3, 4, 5, 0, 3, 0x77, 0, 0, 0, 2, 3, 1, 4, 0x9a, 0, 4, 0x12, 0x34, 0x56, 0x78, 0, 0, 16, 0x3c, 0, 0, 1, 7, 0, 1, 9, 9, 0, 1};
	format in;
	set(&in, 16, 8, 8, BI_RLE8);
	const HIC codec = meet("mrle", &in);
	if (!codec)
		return;
	memcpy(source, stream, sizeof stream);
	draw(codec, &in, sizeof stream, 8, 0, 1, 1);
	ICClose(codec);
}

static void squares(int bits)
{
	format in;
	set(&in, 64, 32, bits, CODE("CRAM"));
	const HIC codec = meet("msvc", &in);
	if (!codec)
		return;
	for (int round = 0; round < 3; ++round) {
		seed = round * 77 + bits;
		for (int index = 0; index < 8000; ++index)
			source[index] = chance();
		draw(codec, &in, round == 2 ? 501 : 8000, bits, 0, 1, 1);
	}
	if (bits == 8)
		draw(codec, &in, 8000, 8, 0, 1, 2);
	draw(codec, &in, 8000, bits, 0, -1, 1);
	if (bits == 16) {
		draw(codec, &in, 8000, 16, BI_BITFIELDS, 1, 1);
		draw(codec, &in, 8000, 24, 0, 1, 1);
	}
	ICClose(codec);
}

/* ---- Cinepak ---- */

static BYTE *stream;
static void put_size(BYTE *at, int size) { at[1] = (BYTE)(size >> 16), at[2] = (BYTE)(size >> 8), at[3] = (BYTE)size; }
static BYTE *open_part(int kind)
{
	BYTE *const at = stream;
	*at = (BYTE)kind;
	stream += 4;
	return at;
}

static void put_book(int kind, int count, BOOL soft)
{
	BYTE *const part = open_part(kind);
	for (int index = 0; index < count; ++index) {
		if (kind & 1 && !(index & 31))
			for (int byte = 0; byte < 4; ++byte)
				*stream++ = 0xa5;
		if (kind & 1 && !(0xa5a5a5a5u << (index & 31) >> 31))
			continue;
		for (int byte = 0; byte < (kind & 4 ? 4 : 6); ++byte)
			*stream++ = soft ? (BYTE)(byte < 4 ? 64 + (chance() & 127) : (chance() & 31) - 16) : chance();
	}
	put_size(part, (int)(stream - part));
}

static void put_squares(int kind, int count)
{
	BYTE *const part = open_part(kind);
	if (kind == 0x32)
		while (count--)
			*stream++ = chance() & 31;
	else {
		/* A word of answers, and then what they ask for. */
		DWORD bits = 0;
		int left = 0;
		BYTE names[200];
		BYTE *word = NULL;
		int waiting = 0;
		for (int square = 0; square < count; ++square)
			for (int question = kind == 0x31 ? 0 : 1; question < 2; ++question) {
				if (!left) {
					memcpy(stream, names, waiting), stream += waiting, waiting = 0;
					word = stream, stream += 4;
					for (int byte = 0; byte < 4; ++byte)
						word[byte] = chance();
					bits = (DWORD)word[0] << 24 | (DWORD)word[1] << 16 | (DWORD)word[2] << 8 | word[3];
					left = 32;
				}
				const BOOL yes = bits >> 31;
				bits <<= 1, --left;
				if (!question && !yes)
					break;
				if (question)
					for (int name = 0; name < (yes ? 4 : 1); ++name)
						names[waiting++] = chance() & 31;
			}
		memcpy(stream, names, waiting), stream += waiting;
	}
	put_size(part, (int)(stream - part));
}

static int frame(int number, int width, int height, BOOL soft)
{
	const int strips = 2;
	stream = source;
	source[0] = number & 1;
	source[4] = (BYTE)(width >> 8), source[5] = (BYTE)width, source[6] = (BYTE)(height >> 8), source[7] = (BYTE)height, source[8] = 0, source[9] = strips;
	stream += 10;
	for (int strip = 0; strip < strips; ++strip) {
		BYTE *const start = stream;
		*stream = number ? 0x11 : 0x10;
		stream += 4;
		*stream++ = 0, *stream++ = 0, *stream++ = 0, *stream++ = 0, *stream++ = 0, *stream++ = (BYTE)(height / strips), *stream++ = (BYTE)(width >> 8), *stream++ = (BYTE)width;
		if (!number || strip == 0) {
			put_book(number ? 0x21 : 0x20, 32, soft);
			put_book(number ? 0x23 : 0x22, 32, soft);
		}
		put_squares(number == 0 ? 0x30 : number == 1 ? 0x31 : 0x32, width / 4 * (height / strips / 4));
		put_size(start, (int)(stream - start));
	}
	put_size(source, (int)(stream - source));
	source[0] = number & 1;
	return (int)(stream - source);
}
