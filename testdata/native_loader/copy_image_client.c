/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What CopyImage makes of bitmaps of every depth, with each of its flags and to other sizes: the kind of the copy, its colours and its
 * pixels, and what becomes of the original. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "copy_image_answers.inc"
#endif

static DWORD sum_of(const void *data, SIZE_T size)
{
	const BYTE *const bytes = data;
	DWORD sum = 0x811c9dc5;
	for (SIZE_T at = 0; at < size; ++at)
		sum = (sum ^ bytes[at]) * 0x01000193;
	return sum;
}

typedef struct colours {
	BITMAPINFOHEADER header;
	RGBQUAD table[256];
} colours;

static HBITMAP make(WORD depth, BOOL section, BOOL down, BOOL grey)
{
	colours about = {{sizeof(BITMAPINFOHEADER), 5, down ? -3 : 3, 1, depth, BI_RGB}};
	BYTE bits[5 * 4 * 3 + 16];
	void *place;
	HBITMAP made;
	for (int at = 0; at < 256; ++at) {
		about.table[at].rgbRed = (BYTE)(grey ? at * 255 : at * 37);
		about.table[at].rgbGreen = (BYTE)(grey ? at * 255 : 255 - at);
		about.table[at].rgbBlue = (BYTE)(grey ? at * 255 : at * 101 + 9);
	}
	for (int at = 0; at < (int)sizeof bits; ++at)
		bits[at] = (BYTE)(at * 73 + 11);
	if (!section)
		return CreateBitmap(5, 3, 1, depth, bits);
	made = CreateDIBSection(NULL, (BITMAPINFO *)&about, DIB_RGB_COLORS, &place, NULL, 0);
	memcpy(place, bits, ((5 * depth + 31) / 32) * 4 * 3);
	return made;
}

static void tell(HBITMAP picture, BOOL pixels)
{
	DIBSECTION about = {0};
	colours want = {{sizeof(BITMAPINFOHEADER)}};
	BYTE *bits;
	const int size = GetObjectW(picture, sizeof about, &about);
	if (!size) {
		note(" gone");
		return;
	}
	const HDC canvas = CreateCompatibleDC(NULL);
	note(" %d %ldx%ld", size == sizeof about, about.dsBm.bmWidth, about.dsBm.bmHeight);
	note(" of %d, %ld", about.dsBm.bmBitsPixel, about.dsBm.bmWidthBytes);
	if (size == sizeof about) {
		note(" %ld %lu", about.dsBmih.biHeight, about.dsBmih.biCompression);
		note(" %lx", about.dsBitfields[0]);
		RGBQUAD table[256] = {0};
		const HGDIOBJ old = SelectObject(canvas, picture);
		const UINT count = GetDIBColorTable(canvas, 0, 256, table);
		SelectObject(canvas, old);
		note(" %u", count);
		note(" %08lx", sum_of(table, count * sizeof *table));
	}
	want.header.biWidth = about.dsBm.bmWidth;
	want.header.biHeight = -about.dsBm.bmHeight;
	want.header.biPlanes = 1;
	want.header.biBitCount = 24;
	const DWORD room = (DWORD)(((about.dsBm.bmWidth * 24 + 31) / 32) * 4 * about.dsBm.bmHeight);
	bits = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, room + 4);
	const int rows = GetDIBits(canvas, picture, 0, (UINT)about.dsBm.bmHeight, bits, (BITMAPINFO *)&want, DIB_RGB_COLORS);
	note(" rows %d", rows);
	if (pixels)
		note(" %08lx", sum_of(bits, room));
	HeapFree(GetProcessHeap(), 0, bits);
	DeleteDC(canvas);
}
