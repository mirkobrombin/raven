/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Metafiles of 16-bit Windows: played on a context, and turned into enhanced ones and back.
 */
#include "metafile.h"

/* A colour or an operation, which a record holds in two words. */
static DWORD wide(const WORD *words) { return words[0] | (DWORD)words[1] << 16; }

static void hold_first(HANDLETABLE *table, UINT handles, HGDIOBJ object)
{
	for (UINT i = 0; i < handles; ++i)
		if (!table->objectHandle[i]) {
			table->objectHandle[i] = object;
			return;
		}
	DeleteObject(object);
}

static HFONT font_of(const WORD *words, UINT count)
{
	const BYTE *bytes = (const BYTE *)(words + 5);
	LOGFONTA font = {(SHORT)words[0], (SHORT)words[1], (SHORT)words[2], (SHORT)words[3], (SHORT)words[4]};
	font.lfItalic = bytes[0];
	font.lfUnderline = bytes[1];
	font.lfStrikeOut = bytes[2];
	font.lfCharSet = bytes[3];
	font.lfOutPrecision = bytes[4];
	font.lfClipPrecision = bytes[5];
	font.lfQuality = bytes[6];
	font.lfPitchAndFamily = bytes[7];
	const int length = count > 9 ? (count - 9) * 2 : 0;
	for (int i = 0; i < LF_FACESIZE - 1 && i < length && bytes[8 + i]; ++i)
		font.lfFaceName[i] = bytes[8 + i];
	return CreateFontIndirectA(&font);
}

static HBRUSH pattern_of(const BITMAPINFO *info, UINT usage)
{
	record_image image;
	HBRUSH brush = NULL;
	if (!open_image(&image, info, (const BYTE *)info + bitmap_header_size(info, usage), usage))
		return NULL;
	HBITMAP bitmap = CreateBitmap(image.width, image.height, 1, 32, NULL);
	HDC dc = CreateCompatibleDC(NULL);
	HGDIOBJ previous = SelectObject(dc, bitmap);
	BitBlt(dc, 0, 0, image.width, image.height, image.dc, 0, 0, SRCCOPY);
	SelectObject(dc, previous);
	brush = CreatePatternBrush(bitmap);
	DeleteDC(dc);
	DeleteObject(bitmap);
	close_image(&image);
	return brush;
}

/* A region is kept as bands, each with its first and last row and the runs of columns between them. */
static HRGN region_of(const WORD *words, UINT count)
{
	HRGN region = CreateRectRgn(0, 0, 0, 0);
	const UINT bands = count > 5 ? words[5] : 0;
	const WORD *band = words + 11, *end = words + count;
	for (UINT i = 0; i < bands && band + 3 <= end; ++i) {
		const UINT columns = band[0];
		if (band + 3 + columns > end)
			break;
		for (UINT column = 0; column + 1 < columns; column += 2) {
			HRGN part = CreateRectRgn((SHORT)band[3 + column], (SHORT)band[1], (SHORT)band[4 + column], (SHORT)band[2]);
			CombineRgn(region, region, part, RGN_OR);
			DeleteObject(part);
		}
		band += columns + 4;
	}
	return region;
}

/* A bitmap of 16-bit Windows in a record: its kind, width, height, bytes a row, planes and bits a pixel, then its rows. */
static BOOL draw_bitmap16(HDC dc, const WORD *header, const int *to, const int *from, DWORD operation)
{
	HBITMAP bitmap = CreateBitmap((SHORT)header[1], (SHORT)header[2], header[4] & 0xff, header[4] >> 8, header + 5);
	HDC source = CreateCompatibleDC(NULL);
	HGDIOBJ previous = SelectObject(source, bitmap);
	BOOL done = StretchBlt(dc, to[0], to[1], to[2], to[3], source, from[0], from[1], from[2], from[3], operation);
	SelectObject(source, previous);
	DeleteDC(source);
	DeleteObject(bitmap);
	return done;
}
