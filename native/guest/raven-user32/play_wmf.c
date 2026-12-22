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

/* The image transfers. Their numbers come with the last argument first: the operation, the source, then the place it goes to. */
static BOOL draw_transfer(HDC dc, const METARECORD *record, UINT count)
{
	const WORD *words = record->rdParm;
	const DWORD operation = wide(words);
	const WORD type = record->rdFunction;
	const BOOL scaled = type == META_STRETCHBLT || type == META_DIBSTRETCHBLT || type == META_STRETCHDIB, usage = type == META_STRETCHDIB;
	const UINT fixed = 2 + usage + (scaled ? 8 : 6);
	const WORD *field = words + 2 + usage;
	int to[4], from[4] = {0};
	/* A transfer without a source has a word that says nothing where its image would be. */
	const BOOL source = record->rdSize != (DWORD)((type >> 8) + 3);
	if (count < fixed)
		return FALSE;
	if (scaled) {
		from[3] = (SHORT)field[0];
		from[2] = (SHORT)field[1];
		field += 2;
	}
	from[1] = (SHORT)field[0];
	from[0] = (SHORT)field[1];
	field += 2;
	if (!source && !scaled && count > fixed)
		++field;
	to[3] = (SHORT)field[0];
	to[2] = (SHORT)field[1];
	to[1] = (SHORT)field[2];
	to[0] = (SHORT)field[3];
	if (!scaled) {
		from[2] = to[2];
		from[3] = to[3];
	}
	if (!source)
		return PatBlt(dc, to[0], to[1], to[2], to[3], operation);
	const WORD *data = words + fixed;
	if (type == META_BITBLT || type == META_STRETCHBLT)
		return draw_bitmap16(dc, data, to, from, operation);
	const BITMAPINFO *info = (const BITMAPINFO *)data;
	const UINT colors = usage ? words[2] : DIB_RGB_COLORS;
	const BYTE *bits = (const BYTE *)info + bitmap_header_size(info, colors);
	if (usage)
		return StretchDIBits(dc, to[0], to[1], to[2], to[3], from[0], from[1], from[2], from[3], bits, info, colors, operation) != GDI_ERROR;
	record_image image;
	if (!open_image(&image, info, bits, colors))
		return FALSE;
	BOOL done = StretchBlt(dc, to[0], to[1], to[2], to[3], image.dc, from[0], from[1], from[2], from[3], operation);
	close_image(&image);
	return done;
}

static POINT *points_of(const WORD *words, UINT count)
{
	POINT *points = gdi_allocate((SIZE_T)count * sizeof(POINT));
	for (UINT i = 0; points && i < count; ++i) {
		points[i].x = (SHORT)words[i * 2];
		points[i].y = (SHORT)words[i * 2 + 1];
	}
	return points;
}

static BOOL draw_points(HDC dc, WORD type, const WORD *words, UINT count)
{
	UINT figures = type == META_POLYPOLYGON ? words[0] : 1, total = type == META_POLYPOLYGON ? 0 : words[0];
	const WORD *first = words + 1 + (type == META_POLYPOLYGON ? figures : 0);
	BOOL done = FALSE;
	if (1 + figures > count)
		return FALSE;
	INT *counts = gdi_allocate((SIZE_T)figures * sizeof(INT));
	for (UINT i = 0; counts && type == META_POLYPOLYGON && i < figures; ++i) {
		counts[i] = words[1 + i];
		total += counts[i];
	}
	if (counts && (first - words) + total * 2 <= count) {
		POINT *points = points_of(first, total);
		if (points)
			done = type == META_POLYPOLYGON ? PolyPolygon(dc, points, counts, figures) : type == META_POLYGON ? Polygon(dc, points, total) :
				Polyline(dc, points, total);
		gdi_free(points);
	}
	gdi_free(counts);
	return done;
}

static BOOL draw_extended_text(HDC dc, const WORD *words, UINT count)
{
	const int y = (SHORT)words[0], x = (SHORT)words[1], length = (SHORT)words[2];
	const UINT options = words[3];
	const WORD *text = words + 4;
	RECT rect;
	INT *advances = NULL;
	if (length < 0 || count < 4)
		return FALSE;
	if (options & (ETO_OPAQUE | ETO_CLIPPED)) {
		SetRect(&rect, (SHORT)text[0], (SHORT)text[1], (SHORT)text[2], (SHORT)text[3]);
		text += 4;
	}
	const WORD *after = text + (length + 1) / 2;
	if (after > words + count)
		return FALSE;
	if (words + count - after >= length && length) {
		advances = gdi_allocate((SIZE_T)length * sizeof(INT));
		for (int i = 0; advances && i < length; ++i)
			advances[i] = (SHORT)after[i];
	}
	BOOL done = ExtTextOutA(dc, x, y, options, options & (ETO_OPAQUE | ETO_CLIPPED) ? &rect : NULL, (const char *)text, length, advances);
	gdi_free(advances);
	return done;
}

/* The records that make, choose and drop objects; FALSE for any other. */
static BOOL play_objects(HDC dc, HANDLETABLE *table, const METARECORD *record, UINT count, UINT handles)
{
	const WORD *words = record->rdParm;
	HGDIOBJ object = NULL;
	switch (record->rdFunction) {
	case META_SELECTOBJECT:
		object = words[0] < handles ? table->objectHandle[words[0]] : NULL;
		if (object)
			SelectObject(dc, object);
		return TRUE;
	case META_SELECTPALETTE:
		if (words[0] < handles && table->objectHandle[words[0]])
			SelectPalette(dc, table->objectHandle[words[0]], TRUE);
		return TRUE;
	case META_SELECTCLIPREGION:
		SelectClipRgn(dc, words[0] < handles ? table->objectHandle[words[0]] : NULL);
		return TRUE;
	case META_REALIZEPALETTE:
		RealizePalette(dc);
		return TRUE;
	case META_DELETEOBJECT:
		if (words[0] < handles && table->objectHandle[words[0]]) {
			DeleteObject(table->objectHandle[words[0]]);
			table->objectHandle[words[0]] = NULL;
		}
		return TRUE;
	case META_CREATEPENINDIRECT:
		object = CreatePen(words[0], (SHORT)words[1], wide(words + 3));
		break;
	case META_CREATEBRUSHINDIRECT: {
		LOGBRUSH brush = {words[0], wide(words + 1), words[3]};
		object = CreateBrushIndirect(&brush);
		break;
	}
	case META_CREATEFONTINDIRECT:
		object = font_of(words, count);
		break;
	case META_DIBCREATEPATTERNBRUSH:
		object = pattern_of((const BITMAPINFO *)(words + 2), words[1]);
		break;
	case META_CREATEPATTERNBRUSH: {
		HBITMAP bitmap = CreateBitmap((SHORT)words[1], (SHORT)words[2], words[4] & 0xff, words[4] >> 8, words + 16);
		object = CreatePatternBrush(bitmap);
		DeleteObject(bitmap);
		break;
	}
	case META_CREATEPALETTE:
		object = CreatePalette((const LOGPALETTE *)words);
		break;
	case META_CREATEREGION:
		object = region_of(words, count);
		break;
	default:
		return FALSE;
	}
	/* An object that could not be made still takes its number. */
	hold_first(table, handles, object ? object : CreatePen(PS_NULL, 0, 0));
	return TRUE;
}
