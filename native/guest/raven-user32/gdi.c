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

/* The width of a run of glyphs: how many fit in the most allowed, and how far each one reaches. */
BOOL WINAPI GetTextExtentExPointI(HDC dc, LPWORD glyphs, int count, int most, LPINT fit, LPINT reached, LPSIZE size)
{
	TEXTMETRICW metrics;
	int total = 0, fitting = 0;
	const int extra = GetTextCharacterExtra(dc);
	if (count < 0 || !size || !GetTextMetricsW(dc, &metrics)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	for (int i = 0; i < count; ++i) {
		INT width;
		if (!GetCharWidthI(dc, 0, 1, &glyphs[i], &width))
			return FALSE;
		total += width + extra;
		if (fit && total > most)
			continue;
		if (reached)
			reached[i] = total;
		++fitting;
	}
	if (fit)
		*fit = fitting;
	size->cx = total;
	size->cy = metrics.tmHeight;
	return TRUE;
}

BOOL WINAPI GetTextExtentPointI(HDC dc, LPWORD glyphs, int count, LPSIZE size)
{
	return GetTextExtentExPointI(dc, glyphs, count, 0, NULL, NULL, size);
}

static WORD big(const BYTE *bytes) { return (WORD)(bytes[0] << 8 | bytes[1]); }

/* The pairs of the horizontal subtable of format 0, whose glyphs are named by the characters that lead to them. */
static DWORD kerning_pairs(HDC dc, DWORD capacity, KERNINGPAIR *pairs)
{
	const DWORD size = GetFontData(dc, KERNING_TABLE, 0, NULL, 0);
	DWORD found = 0;
	if (size == GDI_ERROR || size < 18)
		return 0;
	OUTLINETEXTMETRICW outline;
	BYTE *table = gdi_allocate(size);
	/* The character of every glyph; the first one that leads there names it. */
	WCHAR *characters = gdi_allocate(0x10000 * sizeof(WCHAR));
	const DWORD ranges_size = GetFontUnicodeRanges(dc, NULL);
	GLYPHSET *ranges = ranges_size ? gdi_allocate(ranges_size) : NULL;
	outline.otmSize = sizeof outline;
	if (!table || !characters || !ranges || GetFontData(dc, KERNING_TABLE, 0, table, size) != size || !GetFontUnicodeRanges(dc, ranges) ||
		!GetOutlineTextMetricsW(dc, sizeof outline, &outline) || !outline.otmEMSquare)
		goto done;
	for (DWORD i = 0; i < ranges->cRanges; ++i)
		for (UINT at = 0; at < ranges->ranges[i].cGlyphs; ++at) {
			WCHAR character = ranges->ranges[i].wcLow + at;
			WORD glyph;
			if (GetGlyphIndicesW(dc, &character, 1, &glyph, GGI_MARK_NONEXISTING_GLYPHS) == 1 && glyph != 0xffff && !characters[glyph])
				characters[glyph] = character;
		}
	const int em = outline.otmTextMetrics.tmHeight - outline.otmTextMetrics.tmInternalLeading;
	const UINT subtables = big(table) ? 0 : big(table + 2);
	DWORD at = 4;
	for (UINT i = 0; i < subtables && at + 14 <= size; ++i) {
		const WORD coverage = big(table + at + 4), count = big(table + at + 6);
		if (coverage >> 8 == 0 && (coverage & 7) == 1)
			for (UINT pair = 0; pair < count && at + 14 + pair * 6 + 6 <= size; ++pair) {
				const BYTE *entry = table + at + 14 + pair * 6;
				const WCHAR first = characters[big(entry)], second = characters[big(entry + 2)];
				const int amount = MulDiv((SHORT)big(entry + 4), em, outline.otmEMSquare);
				if (!first || !second)
					continue;
				if (pairs) {
					if (found >= capacity)
						goto done;
					pairs[found].wFirst = first;
					pairs[found].wSecond = second;
					pairs[found].iKernAmount = amount;
				}
				++found;
			}
		if (!big(table + at + 2))
			break;
		at += big(table + at + 2);
	}
done:
	gdi_free(ranges);
	gdi_free(characters);
	gdi_free(table);
	return found;
}

DWORD WINAPI GetKerningPairsW(HDC dc, DWORD count, LPKERNINGPAIR pairs)
{
	if (pairs && !count) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	return kerning_pairs(dc, count, pairs);
}

DWORD WINAPI GetKerningPairsA(HDC dc, DWORD count, LPKERNINGPAIR pairs)
{
	/* Only the pairs whose characters the code page of the font has. */
	CHARSETINFO charset;
	DWORD total = GetKerningPairsW(dc, 0, NULL), found = 0;
	if (!total || (pairs && !count))
		return 0;
	if (!TranslateCharsetInfo((DWORD *)(ULONG_PTR)GetTextCharset(dc), &charset, TCI_SRCCHARSET))
		charset.ciACP = CP_ACP;
	KERNINGPAIR *wide = gdi_allocate((SIZE_T)total * sizeof(KERNINGPAIR));
	total = wide ? GetKerningPairsW(dc, total, wide) : 0;
	for (DWORD i = 0; i < total; ++i) {
		BYTE first[2] = {0}, second[2] = {0};
		BOOL lost = FALSE, missing = FALSE;
		BOOL *used = charset.ciACP == CP_UTF8 ? NULL : &lost, *used_too = charset.ciACP == CP_UTF8 ? NULL : &missing;
		if (WideCharToMultiByte(charset.ciACP, 0, &wide[i].wFirst, 1, (char *)first, 2, NULL, used) != 1 ||
			WideCharToMultiByte(charset.ciACP, 0, &wide[i].wSecond, 1, (char *)second, 2, NULL, used_too) != 1 || lost || missing)
			continue;
		if (pairs) {
			if (found >= count)
				break;
			pairs[found].wFirst = first[0];
			pairs[found].wSecond = second[0];
			pairs[found].iKernAmount = wide[i].iKernAmount;
		}
		++found;
	}
	gdi_free(wide);
	return found;
}

int WINAPI GetTextFaceA(HDC dc, int count, LPSTR name)
{
	WCHAR face[LF_FACESIZE];
	if (!GetTextFaceW(dc, LF_FACESIZE, face))
		return 0;
	const int needed = WideCharToMultiByte(CP_ACP, 0, face, -1, NULL, 0, NULL, NULL);
	if (!name)
		return needed;
	if (count <= 0)
		return 0;
	char narrow[LF_FACESIZE * 3];
	const int length = WideCharToMultiByte(CP_ACP, 0, face, -1, narrow, sizeof narrow, NULL, NULL);
	const int copied = length < count ? length : count;
	CopyMemory(name, narrow, copied);
	name[copied - 1] = 0;
	return copied;
}

DWORD WINAPI GetGlyphOutlineA(HDC dc, UINT character, UINT format, LPGLYPHMETRICS metrics, DWORD size, LPVOID bytes, const MAT2 *matrix)
{
	if (!(format & GGO_GLYPH_INDEX)) {
		/* A character of two bytes comes with the lead byte above the other one. */
		const char narrow[2] = {character > 0xff ? (char)(character >> 8) : (char)character, (char)character};
		WCHAR wide = 0;
		if (!MultiByteToWideChar(CP_ACP, 0, narrow, character > 0xff ? 2 : 1, &wide, 1))
			return GDI_ERROR;
		character = wide;
	}
	return GetGlyphOutlineW(dc, character, format, metrics, size, bytes, matrix);
}

static BYTE narrow_character(WCHAR character)
{
	char narrow[2] = "";
	return WideCharToMultiByte(CP_ACP, 0, &character, 1, narrow, 2, NULL, NULL) == 1 ? (BYTE)narrow[0] : 0;
}
