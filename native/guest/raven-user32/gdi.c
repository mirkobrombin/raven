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

BOOL WINAPI CombineTransform(LPXFORM result, const XFORM *first, const XFORM *second)
{
	if (!result || !first || !second)
		return FALSE;
	const XFORM one = *first, two = *second;
	result->eM11 = one.eM11 * two.eM11 + one.eM12 * two.eM21;
	result->eM12 = one.eM11 * two.eM12 + one.eM12 * two.eM22;
	result->eM21 = one.eM21 * two.eM11 + one.eM22 * two.eM21;
	result->eM22 = one.eM21 * two.eM12 + one.eM22 * two.eM22;
	result->eDx = one.eDx * two.eM11 + one.eDy * two.eM21 + two.eDx;
	result->eDy = one.eDx * two.eM12 + one.eDy * two.eM22 + two.eDy;
	return TRUE;
}

/* The solid colours of the 16-colour display, then the pens or brushes of each. */
int WINAPI EnumObjects(HDC dc, int type, GOBJENUMPROC callback, LPARAM data)
{
	static const COLORREF colors[] = {
		RGB(0, 0, 0), RGB(255, 255, 255), RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255), RGB(255, 255, 0), RGB(255, 0, 255), RGB(0, 255, 255),
		RGB(128, 0, 0), RGB(0, 128, 0), RGB(128, 128, 0), RGB(0, 0, 128), RGB(128, 0, 128), RGB(0, 128, 128), RGB(128, 128, 128), RGB(192, 192, 192)};
	int answer = 1;
	if (type != OBJ_PEN && type != OBJ_BRUSH) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	for (UINT i = 0; answer && i < ARRAYSIZE(colors); ++i) {
		if (type == OBJ_PEN) {
			LOGPEN pen = {PS_SOLID, {1, 0}, colors[i]};
			answer = callback(&pen, data);
		} else {
			LOGBRUSH brush = {BS_SOLID, colors[i], 0};
			answer = callback(&brush, data);
		}
	}
	for (int hatch = HS_HORIZONTAL; answer && type == OBJ_BRUSH && hatch <= HS_DIAGCROSS; ++hatch) {
		LOGBRUSH brush = {BS_HATCHED, RGB(0, 0, 0), hatch};
		answer = callback(&brush, data);
	}
	return answer;
}

/* Widths of a character in the units a context draws in, as fractions. The font has whole ones here. */
static BOOL float_widths(BOOL done, const INT *widths, UINT count, PFLOAT result)
{
	for (UINT i = 0; done && i < count; ++i)
		result[i] = widths[i];
	return done;
}

BOOL WINAPI GetCharWidthFloatW(HDC dc, UINT first, UINT last, PFLOAT result)
{
	if (last < first || !result) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	INT *widths = gdi_allocate((SIZE_T)(last - first + 1) * sizeof(INT));
	BOOL done = widths && float_widths(GetCharWidth32W(dc, first, last, widths), widths, last - first + 1, result);
	gdi_free(widths);
	return done;
}

BOOL WINAPI GetCharWidthFloatA(HDC dc, UINT first, UINT last, PFLOAT result)
{
	if (last < first || !result || last - first > 0xff) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	INT widths[256];
	return float_widths(GetCharWidth32A(dc, first, last, widths), widths, last - first + 1, result);
}

static BOOL float_shapes(HDC dc, UINT first, UINT last, LPABCFLOAT result, BOOL narrow)
{
	if (last < first || !result || (narrow && last - first > 0xff)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	const UINT count = last - first + 1;
	ABC *shapes = gdi_allocate((SIZE_T)count * sizeof(ABC));
	BOOL done = shapes && (narrow ? GetCharABCWidthsA(dc, first, last, shapes) : GetCharABCWidthsW(dc, first, last, shapes));
	for (UINT i = 0; done && i < count; ++i) {
		result[i].abcfA = shapes[i].abcA;
		result[i].abcfB = shapes[i].abcB;
		result[i].abcfC = shapes[i].abcC;
	}
	gdi_free(shapes);
	return done;
}

BOOL WINAPI GetCharABCWidthsFloatW(HDC dc, UINT first, UINT last, LPABCFLOAT result) { return float_shapes(dc, first, last, result, FALSE); }
BOOL WINAPI GetCharABCWidthsFloatA(HDC dc, UINT first, UINT last, LPABCFLOAT result) { return float_shapes(dc, first, last, result, TRUE); }
