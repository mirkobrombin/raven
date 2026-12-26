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

static void copy(WORD depth, BOOL section, BOOL down, BOOL grey, UINT flags, int width, int height)
{
	const HBITMAP from = make(depth, section, down, grey);
	SetLastError(0xbeef);
	const HBITMAP made = CopyImage(from, IMAGE_BITMAP, width, height, flags);
	const DWORD error = GetLastError();
	note("%s%s%s of %d", section ? "section" : "bitmap", down ? " down" : "", grey ? " grey" : "", depth);
	note(" with %x to %dx%d:", flags, width, height);
	note(" %d %lu %d", made != NULL, made ? 0 : error, made == from);
	if (made)
		tell(made, TRUE);
	note(" from");
	tell(from, FALSE);
	note("\n");
	if (made && made != from)
		DeleteObject(made);
	DeleteObject(from);
}

static void show_icons(void)
{
	static const int sizes[][2] = {{0, 0}, {0, 20}, {20, 0}, {16, 16}, {48, 48}, {32, 32}, {-5, 7}};
	static const UINT flags[] = {0, LR_MONOCHROME, LR_COPYRETURNORG, LR_COPYFROMRESOURCE, LR_DEFAULTSIZE, LR_CREATEDIBSECTION, LR_SHARED};
	for (int kind = IMAGE_ICON; kind <= IMAGE_CURSOR; ++kind) {
		const HANDLE from = kind == IMAGE_ICON ? (HANDLE)LoadIconW(NULL, (const WCHAR *)IDI_APPLICATION) : (HANDLE)LoadCursorW(NULL, (const WCHAR *)IDC_ARROW);
		for (int flag = 0; flag < ARRAYSIZE(flags); ++flag)
			for (int size = 0; size < ARRAYSIZE(sizes); ++size) {
				const HANDLE made = CopyImage(from, kind, sizes[size][0], sizes[size][1], flags[flag]);
				ICONINFO about = {0};
				note("kind %d with %x to %dx%d:", kind, flags[flag], sizes[size][0], sizes[size][1]);
				note(" %d", made != NULL);
				if (made)
					{
						note(" %d", made == from);
						note(" %d", GetIconInfo(made, &about));
					}
				BITMAP mask = {0}, colour = {0};
				if (about.hbmMask)
					GetObjectW(about.hbmMask, sizeof mask, &mask);
				if (about.hbmColor)
					GetObjectW(about.hbmColor, sizeof colour, &colour);
				note(" %d %ldx%ld", about.fIcon, mask.bmWidth, mask.bmHeight);
				note(" %d %ldx%ld", mask.bmBitsPixel, colour.bmWidth, colour.bmHeight);
				note(" %d\n", colour.bmBitsPixel);
				DeleteObject(about.hbmMask);
				DeleteObject(about.hbmColor);
				if (made && made != from)
					DestroyIcon(made);
			}
	}
}

void raven_entry(void)
{
	static const WORD depths[] = {1, 4, 8, 16, 24, 32};
	static const UINT flags[] = {0, LR_MONOCHROME, LR_CREATEDIBSECTION, LR_CREATEDIBSECTION | LR_MONOCHROME, LR_COPYRETURNORG, LR_COPYDELETEORG, LR_COPYFROMRESOURCE,
		LR_DEFAULTSIZE, LR_COPYRETURNORG | LR_COPYDELETEORG, LR_COPYRETURNORG | LR_CREATEDIBSECTION, LR_COPYRETURNORG | LR_MONOCHROME, LR_SHARED};
	static const int sizes[][2] = {{0, 0}, {5, 3}, {10, 0}, {0, 9}, {3, 2}, {-5, 3}};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	for (int depth = 0; depth < ARRAYSIZE(depths); ++depth)
		for (int flag = 0; flag < ARRAYSIZE(flags); ++flag)
			for (int size = 0; size < ARRAYSIZE(sizes); ++size) {
				copy(depths[depth], TRUE, FALSE, FALSE, flags[flag], sizes[size][0], sizes[size][1]);
				if (depths[depth] == 1) {
					copy(1, TRUE, FALSE, TRUE, flags[flag], sizes[size][0], sizes[size][1]);
					copy(1, FALSE, FALSE, FALSE, flags[flag], sizes[size][0], sizes[size][1]);
				}
				if (depths[depth] == 32) {
					copy(32, FALSE, FALSE, FALSE, flags[flag], sizes[size][0], sizes[size][1]);
					copy(32, TRUE, TRUE, FALSE, flags[flag], sizes[size][0], sizes[size][1]);
				}
			}
	show_icons();
	SetLastError(0xbeef);
	const HANDLE nothing = CopyImage(NULL, IMAGE_BITMAP, 0, 0, 0);
	note("nothing %d", nothing != NULL);
	note(" %lu\n", GetLastError());
	SetLastError(0xbeef);
	const HANDLE wrong = CopyImage((HANDLE)1, 7, 0, 0, 0);
	note("wrong %d", wrong != NULL);
	note(" %lu\n", GetLastError());
	measured_end();
}
