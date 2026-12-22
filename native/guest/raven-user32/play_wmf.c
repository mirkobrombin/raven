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

BOOL WINAPI PlayMetaFileRecord(HDC dc, LPHANDLETABLE table, LPMETARECORD record, UINT handles)
{
	const WORD *words = record->rdParm;
	const UINT count = record->rdSize >= 3 ? record->rdSize - 3 : 0;
	const int first = count ? (SHORT)words[0] : 0, second = count > 1 ? (SHORT)words[1] : 0, third = count > 2 ? (SHORT)words[2] : 0,
		fourth = count > 3 ? (SHORT)words[3] : 0;
	if (play_objects(dc, table, record, count, handles))
		return TRUE;
	switch (record->rdFunction) {
	case META_SETBKCOLOR: return SetBkColor(dc, wide(words)) != CLR_INVALID;
	case META_SETTEXTCOLOR: return SetTextColor(dc, wide(words)) != CLR_INVALID;
	case META_SETBKMODE: return SetBkMode(dc, first) != 0;
	case META_SETMAPMODE: return SetMapMode(dc, first) != 0;
	case META_SETROP2: return SetROP2(dc, first) != 0;
	case META_SETPOLYFILLMODE: return SetPolyFillMode(dc, first) != 0;
	case META_SETSTRETCHBLTMODE: return SetStretchBltMode(dc, first) != 0;
	case META_SETTEXTCHAREXTRA: SetTextCharacterExtra(dc, first); return TRUE;
	case META_SETTEXTJUSTIFICATION: return SetTextJustification(dc, second, first);
	case META_SETTEXTALIGN: return SetTextAlign(dc, words[0]) != GDI_ERROR;
	case META_SETMAPPERFLAGS: return SetMapperFlags(dc, wide(words)) != GDI_ERROR;
	case META_SETLAYOUT: return SetLayout(dc, wide(words)) != GDI_ERROR;
	case META_SETWINDOWORG: return SetWindowOrgEx(dc, second, first, NULL);
	case META_SETWINDOWEXT: return SetWindowExtEx(dc, second, first, NULL);
	case META_SETVIEWPORTORG: return SetViewportOrgEx(dc, second, first, NULL);
	case META_SETVIEWPORTEXT: return SetViewportExtEx(dc, second, first, NULL);
	case META_OFFSETWINDOWORG: return OffsetWindowOrgEx(dc, second, first, NULL);
	case META_OFFSETVIEWPORTORG: return OffsetViewportOrgEx(dc, second, first, NULL);
	case META_SCALEWINDOWEXT: return ScaleWindowExtEx(dc, fourth, third, second, first, NULL);
	case META_SCALEVIEWPORTEXT: return ScaleViewportExtEx(dc, fourth, third, second, first, NULL);
	case META_SAVEDC: return SaveDC(dc) != 0;
	case META_RESTOREDC: return RestoreDC(dc, first);
	case META_MOVETO: return MoveToEx(dc, second, first, NULL);
	case META_LINETO: return LineTo(dc, second, first);
	case META_RECTANGLE: return Rectangle(dc, fourth, third, second, first);
	case META_ELLIPSE: return Ellipse(dc, fourth, third, second, first);
	case META_ROUNDRECT: return RoundRect(dc, (SHORT)words[5], (SHORT)words[4], fourth, third, second, first);
	case META_ARC: return Arc(dc, (SHORT)words[7], (SHORT)words[6], (SHORT)words[5], (SHORT)words[4], fourth, third, second, first);
	case META_CHORD: return Chord(dc, (SHORT)words[7], (SHORT)words[6], (SHORT)words[5], (SHORT)words[4], fourth, third, second, first);
	case META_PIE: return Pie(dc, (SHORT)words[7], (SHORT)words[6], (SHORT)words[5], (SHORT)words[4], fourth, third, second, first);
	case META_POLYGON:
	case META_POLYLINE:
	case META_POLYPOLYGON: return count && draw_points(dc, record->rdFunction, words, count);
	case META_EXCLUDECLIPRECT: return ExcludeClipRect(dc, fourth, third, second, first) != ERROR;
	case META_INTERSECTCLIPRECT: return IntersectClipRect(dc, fourth, third, second, first) != ERROR;
	case META_OFFSETCLIPRGN: return OffsetClipRgn(dc, second, first) != ERROR;
	case META_PATBLT: return PatBlt(dc, (SHORT)words[5], (SHORT)words[4], fourth, third, wide(words));
	case META_SETPIXEL: return SetPixelV(dc, fourth, third, wide(words));
	case META_FLOODFILL: return ExtFloodFill(dc, fourth, third, wide(words), FLOODFILLBORDER);
	case META_EXTFLOODFILL: return ExtFloodFill(dc, (SHORT)words[4], fourth, wide(words + 1), words[0]);
	case META_TEXTOUT: {
		const WORD *place = words + 1 + (words[0] + 1) / 2;
		return place + 2 <= words + count && TextOutA(dc, (SHORT)place[1], (SHORT)place[0], (const char *)(words + 1), words[0]);
	}
	case META_EXTTEXTOUT: return count >= 4 && draw_extended_text(dc, words, count);
	case META_BITBLT:
	case META_STRETCHBLT:
	case META_DIBBITBLT:
	case META_DIBSTRETCHBLT:
	case META_STRETCHDIB: return draw_transfer(dc, record, count);
	case META_SETDIBTODEV: {
		const BITMAPINFO *info = (const BITMAPINFO *)(words + 9);
		return SetDIBitsToDevice(dc, (SHORT)words[8], (SHORT)words[7], words[6], words[5], (SHORT)words[4], (SHORT)words[3], words[2], words[1],
			(const BYTE *)info + bitmap_header_size(info, words[0]), info, words[0]) != 0;
	}
	case META_FILLREGION:
		return words[0] < handles && words[1] < handles && FillRgn(dc, table->objectHandle[words[1]], table->objectHandle[words[0]]);
	case META_FRAMEREGION:
		return words[2] < handles && words[3] < handles && FrameRgn(dc, table->objectHandle[words[3]], table->objectHandle[words[2]], second, first);
	case META_INVERTREGION: return words[0] < handles && InvertRgn(dc, table->objectHandle[words[0]]);
	case META_PAINTREGION: return words[0] < handles && PaintRgn(dc, table->objectHandle[words[0]]);
	}
	/* Escapes and what is not known here draw nothing. */
	return TRUE;
}

static int CALLBACK play_each(HDC dc, HANDLETABLE *table, METARECORD *record, int handles, LPARAM data)
{
	return PlayMetaFileRecord(dc, table, record, handles) || TRUE;
}

BOOL WINAPI EnumMetaFile(HDC dc, HMETAFILE metafile, MFENUMPROC callback, LPARAM data)
{
	UINT size;
	BOOL more = TRUE;
	BYTE *bytes = metafile_bytes(metafile, FALSE, &size);
	if (!bytes)
		return FALSE;
	const METAHEADER *header = (const METAHEADER *)bytes;
	const UINT handles = header->mtNoObjects;
	HANDLETABLE *table = gdi_allocate((handles + 1) * sizeof(HGDIOBJ));
	HGDIOBJ pen = dc ? GetCurrentObject(dc, OBJ_PEN) : NULL, brush = dc ? GetCurrentObject(dc, OBJ_BRUSH) : NULL,
		font = dc ? GetCurrentObject(dc, OBJ_FONT) : NULL;
	for (UINT at = header->mtHeaderSize * 2; table && more && at + 6 <= size;) {
		METARECORD *record = (METARECORD *)(bytes + at);
		if (!record->rdFunction || record->rdSize < 3 || record->rdSize > (size - at) / 2)
			break;
		more = callback(dc, table, record, handles, data);
		at += record->rdSize * 2;
	}
	/* The context lets go of the metafile's objects before they are deleted. */
	if (dc) {
		SelectObject(dc, pen);
		SelectObject(dc, brush);
		SelectObject(dc, font);
	}
	for (UINT i = 0; table && i < handles; ++i)
		if (table->objectHandle[i])
			DeleteObject(table->objectHandle[i]);
	gdi_free(table);
	gdi_free(bytes);
	return more;
}

BOOL WINAPI PlayMetaFile(HDC dc, HMETAFILE metafile)
{
	if (!dc) {
		SetLastError(ERROR_INVALID_HANDLE);
		return FALSE;
	}
	return EnumMetaFile(dc, metafile, play_each, 0);
}

/* An enhanced metafile that became one of 16-bit Windows goes along with it, in pieces, as comments of this form in escapes. */
#pragma pack(push, 2)
typedef struct {
	WORD escape, bytes;
	DWORD identifier, type, version;
	WORD checksum;
	DWORD flags, pieces, size, rest, total;
} embedded;
#pragma pack(pop)

enum { COMMENT_IDENTIFIER = 0x43464d57, PIECE_SIZE = 0x2000 };

/* The enhanced metafile a metafile carries in its comments, if it does. */
static HENHMETAFILE carried_metafile(const BYTE *bytes, UINT size)
{
	BYTE *whole = NULL;
	DWORD total = 0, filled = 0;
	HENHMETAFILE made = NULL;
	for (UINT at = ((const METAHEADER *)bytes)->mtHeaderSize * 2; at + 6 <= size;) {
		const METARECORD *record = (const METARECORD *)(bytes + at);
		if (!record->rdFunction || record->rdSize < 3 || record->rdSize > (size - at) / 2)
			break;
		const embedded *piece = (const embedded *)record->rdParm;
		if (record->rdFunction == META_ESCAPE && record->rdSize * 2 >= 6 + sizeof *piece && piece->escape == MFCOMMENT && piece->identifier == COMMENT_IDENTIFIER &&
			piece->type == 1) {
			if (!whole) {
				total = piece->total;
				whole = total <= size ? gdi_allocate(total) : NULL;
			}
			if (!whole || piece->total != total || piece->size > total - filled || piece->size > record->rdSize * 2 - 6 - sizeof *piece)
				break;
			CopyMemory(whole + filled, piece + 1, piece->size);
			filled += piece->size;
		}
		at += record->rdSize * 2;
	}
	if (whole && filled == total)
		made = SetEnhMetaFileBits(total, whole);
	gdi_free(whole);
	return made;
}

HENHMETAFILE WINAPI SetWinMetaFileBits(UINT size, const BYTE *bytes, HDC reference, const METAFILEPICT *picture)
{
	HMETAFILE metafile = SetMetaFileBitsEx(size, bytes);
	if (!metafile)
		return NULL;
	HENHMETAFILE made = carried_metafile(bytes, size);
	if (made) {
		DeleteMetaFile(metafile);
		return made;
	}
	HDC screen = reference ? reference : GetDC(NULL);
	const int pixels_x = GetDeviceCaps(screen, HORZRES), pixels_y = GetDeviceCaps(screen, VERTRES);
	const int millimetres_x = GetDeviceCaps(screen, HORZSIZE), millimetres_y = GetDeviceCaps(screen, VERTSIZE);
	const int mode = picture ? picture->mm : MM_ANISOTROPIC;
	const BOOL scales = mode == MM_ANISOTROPIC || mode == MM_ISOTROPIC;
	RECT frame = {0, 0, picture ? picture->xExt : 0, picture ? picture->yExt : 0};
	/* Extents that scale give the size of the picture in hundredths of a millimetre; negative ones give a proportion alone. */
	const BOOL sized = scales && frame.right > 0 && frame.bottom > 0;
	HDC dc = CreateEnhMetaFileW(screen, NULL, sized ? &frame : NULL, NULL);
	if (dc) {
		if (scales) {
			const int width = sized ? MulDiv(frame.right, pixels_x, millimetres_x * 100) : pixels_x;
			const int height = sized ? MulDiv(frame.bottom, pixels_y, millimetres_y * 100) : pixels_y;
			SetMapMode(dc, mode);
			SetViewportExtEx(dc, width ? width : 1, height ? height : 1, NULL);
			SetWindowExtEx(dc, width ? width : 1, height ? height : 1, NULL);
		} else
			SetMapMode(dc, mode);
		PlayMetaFile(dc, metafile);
		made = CloseEnhMetaFile(dc);
	}
	if (!reference)
		ReleaseDC(NULL, screen);
	DeleteMetaFile(metafile);
	return made;
}

static void add_record(BYTE **at, WORD function, const WORD *words, UINT count)
{
	METARECORD *record = (METARECORD *)*at;
	record->rdSize = 3 + count;
	record->rdFunction = function;
	CopyMemory(record->rdParm, words, count * 2);
	*at += record->rdSize * 2;
}

UINT WINAPI GetWinMetaFileBits(HENHMETAFILE metafile, UINT size, LPBYTE bytes, INT mode, HDC reference)
{
	/* The picture as one image, in the units the mode has, and the enhanced metafile itself for who reads it back. */
	enum { LARGEST = 1200 };
	ENHMETAHEADER header;
	if (!GetEnhMetaFileHeader(metafile, sizeof header, &header))
		return 0;
	const int frame_width = header.rclFrame.right - header.rclFrame.left, frame_height = header.rclFrame.bottom - header.rclFrame.top;
	int width = MulDiv(frame_width, header.szlDevice.cx, header.szlMillimeters.cx * 100);
	int height = MulDiv(frame_height, header.szlDevice.cy, header.szlMillimeters.cy * 100);
	width = width < 1 ? 1 : width;
	height = height < 1 ? 1 : height;
	if (width > LARGEST || height > LARGEST) {
		const int longest = width > height ? width : height;
		width = MulDiv(width, LARGEST, longest);
		height = MulDiv(height, LARGEST, longest);
		width = width < 1 ? 1 : width;
		height = height < 1 ? 1 : height;
	}
	const UINT stride = (width * 3 + 3) / 4 * 4, image_size = stride * height, pieces = (header.nBytes + PIECE_SIZE - 1) / PIECE_SIZE;
	const UINT comment = 6 + sizeof(embedded), picture = 6 + 22 + sizeof(BITMAPINFOHEADER) + image_size;
	const UINT needed = sizeof(METAHEADER) + pieces * comment + (header.nBytes + 1) / 2 * 2 + 8 + 2 * 10 + picture + 6;
	if (!bytes)
		return needed;
	if (size < needed) {
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return 0;
	}
	UINT whole;
	BYTE *file = metafile_bytes(metafile, TRUE, &whole);
	if (!file)
		return 0;
	BYTE *at = bytes + sizeof(METAHEADER);
	WORD *sum_field = NULL;
	for (UINT piece = 0, done = 0; piece < pieces; ++piece) {
		const UINT part = whole - done < PIECE_SIZE ? whole - done : PIECE_SIZE, padded = (part + 1) / 2 * 2;
		METARECORD *record = (METARECORD *)at;
		embedded *head = (embedded *)record->rdParm;
		record->rdSize = (comment + padded) / 2;
		record->rdFunction = META_ESCAPE;
		ZeroMemory(head, sizeof *head + padded);
		head->escape = MFCOMMENT;
		head->bytes = (WORD)(sizeof *head - 4 + part);
		head->identifier = COMMENT_IDENTIFIER;
		head->type = 1;
		head->version = 0x10000;
		head->pieces = pieces;
		head->size = part;
		head->rest = whole - done - part;
		head->total = whole;
		if (!piece)
			sum_field = &head->checksum;
		CopyMemory(head + 1, file + done, part);
		done += part;
		at += record->rdSize * 2;
	}
	/* The extent of the window in the units of the mode; one that does not scale draws upwards. */
	int across = width, down = height;
	switch (mode) {
	case MM_LOMETRIC: across = frame_width / 10; down = -frame_height / 10; break;
	case MM_HIMETRIC: across = frame_width; down = -frame_height; break;
	case MM_LOENGLISH: across = MulDiv(frame_width, 100, 2540); down = -MulDiv(frame_height, 100, 2540); break;
	case MM_HIENGLISH: across = MulDiv(frame_width, 1000, 2540); down = -MulDiv(frame_height, 1000, 2540); break;
	case MM_TWIPS: across = MulDiv(frame_width, 1440, 2540); down = -MulDiv(frame_height, 1440, 2540); break;
	}
	add_record(&at, META_SETMAPMODE, (const WORD[]){(WORD)mode}, 1);
	add_record(&at, META_SETWINDOWORG, (const WORD[]){0, 0}, 2);
	add_record(&at, META_SETWINDOWEXT, (const WORD[]){(WORD)down, (WORD)across}, 2);
	METARECORD *image = (METARECORD *)at;
	WORD *words = image->rdParm;
	image->rdSize = picture / 2;
	image->rdFunction = META_STRETCHDIB;
	words[0] = (WORD)SRCCOPY;
	words[1] = (WORD)(SRCCOPY >> 16);
	words[2] = DIB_RGB_COLORS;
	words[3] = height;
	words[4] = width;
	words[5] = words[6] = 0;
	words[7] = (WORD)down;
	words[8] = (WORD)across;
	words[9] = words[10] = 0;
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), width, height, 1, 24, BI_RGB, image_size}};
	CopyMemory(words + 11, &info.bmiHeader, sizeof info.bmiHeader);
	void *pixels = NULL;
	HDC canvas = CreateCompatibleDC(reference);
	HBITMAP bitmap = CreateDIBSection(NULL, &(BITMAPINFO){{sizeof(BITMAPINFOHEADER), width, height, 1, 32, BI_RGB}}, DIB_RGB_COLORS, &pixels, NULL, 0);
	HGDIOBJ previous = SelectObject(canvas, bitmap);
	RECT area = {0, 0, width, height};
	PatBlt(canvas, 0, 0, width, height, WHITENESS);
	PlayEnhMetaFile(canvas, metafile, &area);
	BYTE *rows = (BYTE *)(words + 11) + sizeof info.bmiHeader;
	ZeroMemory(rows, image_size);
	for (int row = 0; row < height; ++row)
		for (int column = 0; column < width; ++column)
			CopyMemory(rows + row * stride + column * 3, (BYTE *)pixels + (row * width + column) * 4, 3);
	SelectObject(canvas, previous);
	DeleteObject(bitmap);
	DeleteDC(canvas);
	at += image->rdSize * 2;
	((METARECORD *)at)->rdSize = 3;
	((METARECORD *)at)->rdFunction = 0;
	at += 6;
	METAHEADER *head = (METAHEADER *)bytes;
	head->mtType = 1;
	head->mtHeaderSize = sizeof *head / 2;
	head->mtVersion = 0x300;
	head->mtSize = (at - bytes) / 2;
	head->mtNoObjects = 0;
	head->mtMaxRecord = image->rdSize > (comment + PIECE_SIZE) / 2 ? image->rdSize : (comment + PIECE_SIZE) / 2;
	head->mtNoParameters = 0;
	/* All the words of the file add up to nothing. */
	WORD sum = 0;
	for (UINT i = 0; i < head->mtSize; ++i)
		sum += ((const WORD *)bytes)[i];
	if (sum_field)
		*sum_field = (WORD)-sum;
	gdi_free(file);
	return at - bytes;
}
