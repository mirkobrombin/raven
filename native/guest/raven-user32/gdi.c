/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The GDI functions that are made of other ones: older forms, enumerations, and measures of fonts in other units.
 */
#include "metafile.h"

/* The table with the kerning pairs, as GetFontData names it. */
#define KERNING_TABLE 0x6e72656b

BOOL WINAPI LineDDA(int x, int y, int end_x, int end_y, LINEDDAPROC callback, LPARAM data)
{
	/* Every point but the last, by whole steps along the longer axis. */
	const int across = end_x < x ? -1 : 1, down = end_y < y ? -1 : 1;
	const int width = (end_x - x) * across, height = (end_y - y) * down;
	const BOOL flat = width > height;
	const int steps = flat ? width : height, other = flat ? height : width;
	int error = 2 * other - steps;
	for (int i = 0; i < steps; ++i) {
		callback(x, y, data);
		if (error > 0 || (!error && !flat)) {
			if (flat)
				y += down;
			else
				x += across;
			error -= 2 * steps;
		}
		error += 2 * other;
		if (flat)
			x += across;
		else
			y += down;
	}
	return TRUE;
}

BOOL WINAPI PolyTextOutW(HDC dc, const POLYTEXTW *texts, int count)
{
	for (int i = 0; i < count; ++i)
		if (!ExtTextOutW(dc, texts[i].x, texts[i].y, texts[i].uiFlags, &texts[i].rcl, texts[i].lpstr, texts[i].n, texts[i].pdx))
			return FALSE;
	return TRUE;
}

BOOL WINAPI PolyTextOutA(HDC dc, const POLYTEXTA *texts, int count)
{
	for (int i = 0; i < count; ++i)
		if (!ExtTextOutA(dc, texts[i].x, texts[i].y, texts[i].uiFlags, &texts[i].rcl, texts[i].lpstr, texts[i].n, texts[i].pdx))
			return FALSE;
	return TRUE;
}

HBITMAP WINAPI CreateBitmapIndirect(const BITMAP *bitmap)
{
	if (!bitmap || bitmap->bmType || bitmap->bmWidthBytes & 1 || bitmap->bmWidthBytes * 8 < bitmap->bmWidth * bitmap->bmBitsPixel * bitmap->bmPlanes) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	return CreateBitmap(bitmap->bmWidth, bitmap->bmHeight, bitmap->bmPlanes, bitmap->bmBitsPixel, bitmap->bmBits);
}

HBITMAP WINAPI CreateDiscardableBitmap(HDC dc, int width, int height)
{
	return CreateCompatibleBitmap(dc, width, height);
}

HBRUSH WINAPI CreateDIBPatternBrushPt(const void *packed, UINT usage)
{
	const BITMAPINFO *info = packed;
	record_image image;
	if (!packed || usage > DIB_PAL_COLORS || !open_image(&image, info, (const BYTE *)packed + bitmap_header_size(info, usage), usage)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	HBITMAP bitmap = CreateBitmap(image.width, image.height, 1, 32, NULL);
	HDC dc = CreateCompatibleDC(NULL);
	HGDIOBJ previous = SelectObject(dc, bitmap);
	BitBlt(dc, 0, 0, image.width, image.height, image.dc, 0, 0, SRCCOPY);
	SelectObject(dc, previous);
	DeleteDC(dc);
	HBRUSH brush = CreatePatternBrush(bitmap);
	DeleteObject(bitmap);
	close_image(&image);
	return brush;
}

HBRUSH WINAPI CreateDIBPatternBrush(HGLOBAL packed, UINT usage)
{
	const void *bits = GlobalLock(packed);
	HBRUSH brush = bits ? CreateDIBPatternBrushPt(bits, usage) : NULL;
	if (bits)
		GlobalUnlock(packed);
	return brush;
}
