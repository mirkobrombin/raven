/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Enhanced metafiles played on a context. The mapping of the metafile is followed here and goes, with the place the picture takes, into
 * the world transform of the context, whose own mapping stays.
 */
#include "metafile.h"

/* Records of Windows 2000 and later that the public header leaves out. */
#define EMR_SMALLTEXTOUT 108
#define EMR_SETTEXTJUSTIFICATION 120

typedef struct mapping {
	struct mapping *saved;
	int mode;
	POINT window_origin, viewport_origin;
	SIZE window, viewport;
	XFORM world;
} mapping;

/* What playing keeps, with the table of objects that callbacks see at its end. */
typedef struct {
	mapping map;
	/* From the pixels of the metafile to the logical units of the context. */
	XFORM picture;
	SIZE pixels, millimetres;
	/* The clip region the context came with, which the metafile's regions stay within. */
	HRGN clip;
	HANDLETABLE table;
} player;

static const XFORM identity = {1, 0, 0, 1, 0, 0};

static XFORM multiply(const XFORM *first, const XFORM *second)
{
	XFORM result;
	result.eM11 = first->eM11 * second->eM11 + first->eM12 * second->eM21;
	result.eM12 = first->eM11 * second->eM12 + first->eM12 * second->eM22;
	result.eM21 = first->eM21 * second->eM11 + first->eM22 * second->eM21;
	result.eM22 = first->eM21 * second->eM12 + first->eM22 * second->eM22;
	result.eDx = first->eDx * second->eM11 + first->eDy * second->eM21 + second->eDx;
	result.eDy = first->eDx * second->eM12 + first->eDy * second->eM22 + second->eDy;
	return result;
}

static XFORM page(const mapping *map)
{
	double x = map->window.cx ? (double)map->viewport.cx / map->window.cx : 1, y = map->window.cy ? (double)map->viewport.cy / map->window.cy : 1;
	if (map->mode == MM_ISOTROPIC) {
		double across = x < 0 ? -x : x, down = y < 0 ? -y : y, both = across < down ? across : down;
		x = x < 0 ? -both : both;
		y = y < 0 ? -both : both;
	}
	XFORM result = {(FLOAT)x, 0, 0, (FLOAT)y, (FLOAT)(map->viewport_origin.x - map->window_origin.x * x),
		(FLOAT)(map->viewport_origin.y - map->window_origin.y * y)};
	return result;
}

static void apply_mapping(player *play, HDC dc)
{
	XFORM to_pixels = page(&play->map), logical = multiply(&play->map.world, &to_pixels), total = multiply(&logical, &play->picture);
	SetWorldTransform(dc, &total);
}

static void set_extents(mapping *map, const player *play, int units_x, int units_y, int per)
{
	/* So many units are `per` hundredths of a millimetre. */
	map->window.cx = MulDiv(play->millimetres.cx * 100, units_x, per);
	map->window.cy = MulDiv(play->millimetres.cy * 100, units_y, per);
	map->viewport.cx = play->pixels.cx;
	map->viewport.cy = -play->pixels.cy;
}

static void set_mode(player *play, int mode)
{
	mapping *map = &play->map;
	if (mode == MM_ISOTROPIC && map->mode == MM_ISOTROPIC)
		return;
	switch (mode) {
	case MM_TEXT:
		map->window.cx = map->window.cy = map->viewport.cx = map->viewport.cy = 1;
		break;
	case MM_LOMETRIC:
	case MM_ISOTROPIC:
		set_extents(map, play, 1, 1, 10);
		break;
	case MM_HIMETRIC:
		set_extents(map, play, 1, 1, 1);
		break;
	case MM_LOENGLISH:
		set_extents(map, play, 100, 100, 2540);
		break;
	case MM_HIENGLISH:
		set_extents(map, play, 1000, 1000, 2540);
		break;
	case MM_TWIPS:
		set_extents(map, play, 1440, 1440, 2540);
		break;
	case MM_ANISOTROPIC:
		break;
	default:
		return;
	}
	map->mode = mode;
}

static BOOL scales(const mapping *map) { return map->mode == MM_ISOTROPIC || map->mode == MM_ANISOTROPIC; }

/* The region of a record, whose rectangles are in the units it is given in. */
static HRGN read_region(const RGNDATA *data, DWORD size)
{
	HRGN region = CreateRectRgn(0, 0, 0, 0);
	const RECT *rects = (const RECT *)data->Buffer;
	DWORD count = size >= sizeof(RGNDATAHEADER) ? data->rdh.nCount : 0;
	if (count > (size - sizeof(RGNDATAHEADER)) / sizeof(RECT))
		count = 0;
	for (DWORD i = 0; i < count; ++i) {
		HRGN part = CreateRectRgnIndirect(&rects[i]);
		CombineRgn(region, region, part, RGN_OR);
		DeleteObject(part);
	}
	return region;
}

/* A region in pixels of the metafile, as pixels of the context. */
static HRGN device_region(player *play, HDC dc, const RGNDATA *data, DWORD size)
{
	HRGN region = CreateRectRgn(0, 0, 0, 0);
	const RECT *rects = (const RECT *)data->Buffer;
	DWORD count = size >= sizeof(RGNDATAHEADER) ? data->rdh.nCount : 0;
	if (count > (size - sizeof(RGNDATAHEADER)) / sizeof(RECT))
		count = 0;
	SetWorldTransform(dc, &play->picture);
	for (DWORD i = 0; i < count; ++i) {
		POINT corners[4] = {{rects[i].left, rects[i].top}, {rects[i].right, rects[i].top}, {rects[i].right, rects[i].bottom}, {rects[i].left, rects[i].bottom}};
		LPtoDP(dc, corners, 4);
		HRGN part = corners[0].y == corners[1].y && corners[1].x == corners[2].x ? CreateRectRgn(corners[0].x, corners[0].y, corners[2].x, corners[2].y) :
			CreatePolygonRgn(corners, 4, ALTERNATE);
		CombineRgn(region, region, part, RGN_OR);
		DeleteObject(part);
	}
	apply_mapping(play, dc);
	return region;
}

static void select_clip(player *play, HDC dc, const EMREXTSELECTCLIPRGN *record)
{
	if (!record->cbRgnData) {
		if (record->iMode == RGN_COPY)
			SelectClipRgn(dc, play->clip);
		return;
	}
	HRGN region = device_region(play, dc, (const RGNDATA *)record->RgnData, record->cbRgnData);
	ExtSelectClipRgn(dc, region, record->iMode);
	if (play->clip)
		ExtSelectClipRgn(dc, play->clip, RGN_AND);
	DeleteObject(region);
}

static POINT *wide_points(const POINTS *points, DWORD count)
{
	POINT *wide = gdi_allocate((SIZE_T)count * sizeof(POINT));
	for (DWORD i = 0; wide && i < count; ++i) {
		wide[i].x = points[i].x;
		wide[i].y = points[i].y;
	}
	return wide;
}

static BOOL draw_points(HDC dc, DWORD type, const POINT *points, DWORD count)
{
	switch (type) {
	case EMR_POLYBEZIER:
		return PolyBezier(dc, points, count);
	case EMR_POLYGON:
		return Polygon(dc, points, count);
	case EMR_POLYLINE:
		return Polyline(dc, points, count);
	case EMR_POLYBEZIERTO:
		return PolyBezierTo(dc, points, count);
	default:
		return PolylineTo(dc, points, count);
	}
}

/* EMR_BITBLT and the transfers like it. */
static BOOL draw_image(HDC dc, const ENHMETARECORD *header)
{
	const EMRSTRETCHBLT *record = (const EMRSTRETCHBLT *)header;
	const BYTE *base = (const BYTE *)header;
	BOOL plain = header->iType == EMR_BITBLT || header->iType == EMR_MASKBLT;
	record_image image, mask = {0};
	BOOL done;
	if (!record->offBmiSrc)
		return PatBlt(dc, record->xDest, record->yDest, record->cxDest, record->cyDest, record->dwRop);
	if (!open_image(&image, (const BITMAPINFO *)(base + record->offBmiSrc), base + record->offBitsSrc, record->iUsageSrc))
		return FALSE;
	if (record->xformSrc.eM11 != 1 || record->xformSrc.eM12 || record->xformSrc.eM21 || record->xformSrc.eM22 != 1 || record->xformSrc.eDx || record->xformSrc.eDy) {
		SetGraphicsMode(image.dc, GM_ADVANCED);
		SetWorldTransform(image.dc, &record->xformSrc);
	}
	int width = plain ? record->cxDest : record->cxSrc, height = plain ? record->cyDest : record->cySrc;
	if (header->iType == EMR_ALPHABLEND) {
		BLENDFUNCTION blend;
		CopyMemory(&blend, &record->dwRop, sizeof blend);
		done = GdiAlphaBlend(dc, record->xDest, record->yDest, record->cxDest, record->cyDest, image.dc, record->xSrc, record->ySrc, width, height, blend);
	} else if (header->iType == EMR_TRANSPARENTBLT) {
		done = GdiTransparentBlt(dc, record->xDest, record->yDest, record->cxDest, record->cyDest, image.dc, record->xSrc, record->ySrc, width, height,
			record->dwRop);
	} else if (header->iType == EMR_MASKBLT && ((const EMRMASKBLT *)header)->offBmiMask) {
		const EMRMASKBLT *masked = (const EMRMASKBLT *)header;
		if (open_image(&mask, (const BITMAPINFO *)(base + masked->offBmiMask), base + masked->offBitsMask, masked->iUsageMask)) {
			HBITMAP bits = CreateBitmap(mask.width, mask.height, 1, 1, NULL);
			HDC copy = CreateCompatibleDC(NULL);
			HGDIOBJ previous = SelectObject(copy, bits);
			BitBlt(copy, 0, 0, mask.width, mask.height, mask.dc, 0, 0, SRCCOPY);
			SelectObject(copy, previous);
			DeleteDC(copy);
			done = MaskBlt(dc, record->xDest, record->yDest, width, height, image.dc, record->xSrc, record->ySrc, bits, masked->xMask, masked->yMask,
				masked->dwRop);
			DeleteObject(bits);
			close_image(&mask);
		} else
			done = FALSE;
	} else {
		done = StretchBlt(dc, record->xDest, record->yDest, record->cxDest, record->cyDest, image.dc, record->xSrc, record->ySrc, width, height, record->dwRop);
	}
	close_image(&image);
	return done;
}

static BOOL draw_parallelogram(HDC dc, const EMRPLGBLT *record)
{
	const BYTE *base = (const BYTE *)record;
	record_image image, mask = {0};
	HBITMAP bits = NULL;
	if (!record->offBmiSrc || !open_image(&image, (const BITMAPINFO *)(base + record->offBmiSrc), base + record->offBitsSrc, record->iUsageSrc))
		return FALSE;
	if (record->offBmiMask && open_image(&mask, (const BITMAPINFO *)(base + record->offBmiMask), base + record->offBitsMask, record->iUsageMask)) {
		HDC copy = CreateCompatibleDC(NULL);
		bits = CreateBitmap(mask.width, mask.height, 1, 1, NULL);
		HGDIOBJ previous = SelectObject(copy, bits);
		BitBlt(copy, 0, 0, mask.width, mask.height, mask.dc, 0, 0, SRCCOPY);
		SelectObject(copy, previous);
		DeleteDC(copy);
		close_image(&mask);
	}
	BOOL done = PlgBlt(dc, (const POINT *)record->aptlDest, image.dc, record->xSrc, record->ySrc, record->cxSrc, record->cySrc, bits, record->xMask, record->yMask);
	if (bits)
		DeleteObject(bits);
	close_image(&image);
	return done;
}

static BOOL draw_text(HDC dc, const ENHMETARECORD *header, const EMRTEXT *text)
{
	const BYTE *base = (const BYTE *)header;
	const RECT *rect = text->fOptions & (ETO_OPAQUE | ETO_CLIPPED) ? (const RECT *)&text->rcl : NULL;
	const INT *advances = text->offDx ? (const INT *)(base + text->offDx) : NULL;
	/* The rest of the options are the record's own. */
	UINT options = text->fOptions & (ETO_OPAQUE | ETO_CLIPPED | ETO_GLYPH_INDEX | ETO_RTLREADING | ETO_IGNORELANGUAGE | ETO_PDY);
	if (text->nChars > (header->nSize - 8) || text->offString > header->nSize || text->offDx > header->nSize)
		return FALSE;
	if (header->iType == EMR_EXTTEXTOUTA)
		return ExtTextOutA(dc, text->ptlReference.x, text->ptlReference.y, options, rect, (const char *)(base + text->offString), text->nChars, advances);
	return ExtTextOutW(dc, text->ptlReference.x, text->ptlReference.y, options, rect, (const WCHAR *)(base + text->offString), text->nChars, advances);
}

/* EMR_SMALLTEXTOUT: the point, the count, the options, the graphics mode, two scales, a rectangle unless the options leave it out, and the
   text, narrow when they say so. */
static BOOL draw_small_text(HDC dc, const ENHMETARECORD *header)
{
	const DWORD *fields = header->dParm;
	const DWORD count = fields[2], options = fields[3];
	const RECT *rect = options & 0x100 ? NULL : (const RECT *)&fields[7];
	const BYTE *text = (const BYTE *)&fields[rect ? 11 : 7];
	const UINT known = options & (ETO_OPAQUE | ETO_CLIPPED | ETO_GLYPH_INDEX | ETO_RTLREADING);
	if (count > header->nSize)
		return FALSE;
	if (!(options & 0x200))
		return ExtTextOutW(dc, fields[0], fields[1], known, rect, (const WCHAR *)text, count, NULL);
	WCHAR *wide = gdi_allocate((SIZE_T)count * sizeof(WCHAR));
	if (!wide)
		return FALSE;
	for (DWORD i = 0; i < count; ++i)
		wide[i] = text[i];
	BOOL done = ExtTextOutW(dc, fields[0], fields[1], known, rect, wide, count, NULL);
	gdi_free(wide);
	return done;
}

static HBRUSH pattern_brush(const EMRCREATEDIBPATTERNBRUSHPT *record)
{
	const BYTE *base = (const BYTE *)record;
	record_image image;
	HBRUSH brush = NULL;
	if (!open_image(&image, (const BITMAPINFO *)(base + record->offBmi), base + record->offBits, record->iUsage))
		return NULL;
	HBITMAP bitmap = record->emr.iType == EMR_CREATEMONOBRUSH ? CreateBitmap(image.width, image.height, 1, 1, NULL) :
		CreateBitmap(image.width, image.height, 1, 32, NULL);
	HDC dc = CreateCompatibleDC(NULL);
	if (dc && bitmap) {
		HGDIOBJ previous = SelectObject(dc, bitmap);
		/* The white of a monochrome pattern is its background. */
		SetBkColor(image.dc, RGB(255, 255, 255));
		BitBlt(dc, 0, 0, image.width, image.height, image.dc, 0, 0, SRCCOPY);
		SelectObject(dc, previous);
		brush = CreatePatternBrush(bitmap);
	}
	if (dc)
		DeleteDC(dc);
	if (bitmap)
		DeleteObject(bitmap);
	close_image(&image);
	return brush;
}

static HPEN extended_pen(const EMREXTCREATEPEN *record)
{
	LOGBRUSH brush = {record->elp.elpBrushStyle, record->elp.elpColor, record->elp.elpHatch};
	DWORD style = record->elp.elpPenStyle;
	/* The pattern of a pen's brush is in the record; the pen takes its colour alone. */
	if (brush.lbStyle != BS_SOLID && brush.lbStyle != BS_HATCHED && brush.lbStyle != BS_NULL) {
		brush.lbStyle = BS_SOLID;
		brush.lbHatch = 0;
	}
	return ExtCreatePen(style, record->elp.elpWidth ? record->elp.elpWidth : 1, &brush, (style & PS_STYLE_MASK) == PS_USERSTYLE ? record->elp.elpNumEntries : 0,
		(style & PS_STYLE_MASK) == PS_USERSTYLE ? record->elp.elpStyleEntry : NULL);
}

static void hold(HANDLETABLE *table, UINT handles, DWORD index, HGDIOBJ object)
{
	if (!index || index >= handles) {
		if (object)
			DeleteObject(object);
		return;
	}
	if (table->objectHandle[index])
		DeleteObject(table->objectHandle[index]);
	table->objectHandle[index] = object;
}

static void restore(player *play, HDC dc, int level)
{
	if (level >= 0)
		return;
	RestoreDC(dc, level);
	for (; level < 0 && play->map.saved; ++level) {
		mapping *saved = play->map.saved;
		play->map = *saved;
		gdi_free(saved);
	}
	apply_mapping(play, dc);
}

/* The records that change the mapping of the metafile; FALSE for any other. */
static BOOL play_mapping(player *play, HDC dc, const ENHMETARECORD *record)
{
	mapping *map = &play->map;
	const LONG *values = (const LONG *)record->dParm;
	XFORM given;
	switch (record->iType) {
	case EMR_SETMAPMODE:
		set_mode(play, values[0]);
		break;
	case EMR_SETWINDOWORGEX:
		map->window_origin.x = values[0];
		map->window_origin.y = values[1];
		break;
	case EMR_SETVIEWPORTORGEX:
		map->viewport_origin.x = values[0];
		map->viewport_origin.y = values[1];
		break;
	case EMR_SETWINDOWEXTEX:
		if (scales(map) && values[0] && values[1]) {
			map->window.cx = values[0];
			map->window.cy = values[1];
		}
		break;
	case EMR_SETVIEWPORTEXTEX:
		if (scales(map) && values[0] && values[1]) {
			map->viewport.cx = values[0];
			map->viewport.cy = values[1];
		}
		break;
	case EMR_SCALEWINDOWEXTEX:
	case EMR_SCALEVIEWPORTEXTEX: {
		SIZE *extent = record->iType == EMR_SCALEWINDOWEXTEX ? &map->window : &map->viewport;
		if (scales(map) && values[0] && values[1] && values[2] && values[3]) {
			extent->cx = MulDiv(extent->cx, values[0], values[1]);
			extent->cy = MulDiv(extent->cy, values[2], values[3]);
			extent->cx = extent->cx ? extent->cx : 1;
			extent->cy = extent->cy ? extent->cy : 1;
		}
		break;
	}
	case EMR_SETWORLDTRANSFORM:
		CopyMemory(&map->world, values, sizeof(XFORM));
		break;
	case EMR_MODIFYWORLDTRANSFORM:
		CopyMemory(&given, values, sizeof given);
		if (values[6] == MWT_IDENTITY)
			map->world = identity;
		else if (values[6] == MWT_LEFTMULTIPLY)
			map->world = multiply(&given, &map->world);
		else if (values[6] == MWT_RIGHTMULTIPLY)
			map->world = multiply(&map->world, &given);
		else
			map->world = given;
		break;
	default:
		return FALSE;
	}
	apply_mapping(play, dc);
	return TRUE;
}

/* The records that change the other state of the context; FALSE for any other. */
static BOOL play_state(player *play, HDC dc, const ENHMETARECORD *record)
{
	const LONG *values = (const LONG *)record->dParm;
	switch (record->iType) {
	case EMR_SAVEDC: {
		mapping *saved = gdi_allocate(sizeof *saved);
		if (saved && SaveDC(dc)) {
			*saved = play->map;
			play->map.saved = saved;
		} else
			gdi_free(saved);
		return TRUE;
	}
	case EMR_RESTOREDC: restore(play, dc, values[0]); return TRUE;
	case EMR_SETBKMODE: SetBkMode(dc, values[0]); return TRUE;
	case EMR_SETPOLYFILLMODE: SetPolyFillMode(dc, values[0]); return TRUE;
	case EMR_SETROP2: SetROP2(dc, values[0]); return TRUE;
	case EMR_SETSTRETCHBLTMODE: SetStretchBltMode(dc, values[0]); return TRUE;
	case EMR_SETTEXTALIGN: SetTextAlign(dc, values[0]); return TRUE;
	case EMR_SETTEXTCOLOR: SetTextColor(dc, values[0]); return TRUE;
	case EMR_SETBKCOLOR: SetBkColor(dc, values[0]); return TRUE;
	case EMR_SETBRUSHORGEX: SetBrushOrgEx(dc, values[0], values[1], NULL); return TRUE;
	case EMR_SETMAPPERFLAGS: SetMapperFlags(dc, values[0]); return TRUE;
	case EMR_SETARCDIRECTION: SetArcDirection(dc, values[0]); return TRUE;
	case EMR_SETMITERLIMIT: {
		/* The limit is a number of its own in the files of Windows and a float in others. */
		FLOAT limit;
		CopyMemory(&limit, values, sizeof limit);
		SetMiterLimit(dc, values[0] < 0x10000 ? (FLOAT)values[0] : limit, NULL);
		return TRUE;
	}
	case EMR_SETLAYOUT: SetLayout(dc, values[0]); return TRUE;
	case EMR_SETTEXTJUSTIFICATION: SetTextJustification(dc, values[0], values[1]); return TRUE;
	case EMR_MOVETOEX: MoveToEx(dc, values[0], values[1], NULL); return TRUE;
	case EMR_OFFSETCLIPRGN: OffsetClipRgn(dc, values[0], values[1]); return TRUE;
	case EMR_EXCLUDECLIPRECT: ExcludeClipRect(dc, values[0], values[1], values[2], values[3]); return TRUE;
	case EMR_INTERSECTCLIPRECT: IntersectClipRect(dc, values[0], values[1], values[2], values[3]); return TRUE;
	case EMR_EXTSELECTCLIPRGN: select_clip(play, dc, (const EMREXTSELECTCLIPRGN *)record); return TRUE;
	case EMR_BEGINPATH: BeginPath(dc); return TRUE;
	case EMR_ENDPATH: EndPath(dc); return TRUE;
	case EMR_CLOSEFIGURE: CloseFigure(dc); return TRUE;
	case EMR_FLATTENPATH: FlattenPath(dc); return TRUE;
	case EMR_WIDENPATH: WidenPath(dc); return TRUE;
	case EMR_ABORTPATH: AbortPath(dc); return TRUE;
	case EMR_SELECTCLIPPATH:
		SelectClipPath(dc, values[0]);
		if (play->clip)
			ExtSelectClipRgn(dc, play->clip, RGN_AND);
		return TRUE;
	}
	return FALSE;
}

/* The records that make, choose and drop objects; FALSE for any other. */
static BOOL play_objects(HDC dc, HANDLETABLE *table, const ENHMETARECORD *record, UINT handles)
{
	const DWORD index = record->dParm[0];
	HGDIOBJ object = NULL;
	switch (record->iType) {
	case EMR_SELECTOBJECT:
	case EMR_SELECTPALETTE:
		object = index & 0x80000000 ? GetStockObject(index & 0x7fffffff) : index < handles ? table->objectHandle[index] : NULL;
		if (object)
			record->iType == EMR_SELECTPALETTE || GetObjectType(object) == OBJ_PAL ? (HGDIOBJ)SelectPalette(dc, object, TRUE) : SelectObject(dc, object);
		return TRUE;
	case EMR_REALIZEPALETTE:
		RealizePalette(dc);
		return TRUE;
	case EMR_DELETEOBJECT:
		hold(table, handles, index, NULL);
		return TRUE;
	case EMR_CREATEPEN:
		object = CreatePenIndirect(&((const EMRCREATEPEN *)record)->lopn);
		break;
	case EMR_EXTCREATEPEN:
		object = extended_pen((const EMREXTCREATEPEN *)record);
		break;
	case EMR_CREATEBRUSHINDIRECT: {
		const LOGBRUSH32 *given = &((const EMRCREATEBRUSHINDIRECT *)record)->lb;
		LOGBRUSH brush = {given->lbStyle, given->lbColor, given->lbHatch};
		object = CreateBrushIndirect(&brush);
		break;
	}
	case EMR_CREATEMONOBRUSH:
	case EMR_CREATEDIBPATTERNBRUSHPT:
		object = pattern_brush((const EMRCREATEDIBPATTERNBRUSHPT *)record);
		break;
	case EMR_EXTCREATEFONTINDIRECTW:
		object = CreateFontIndirectW((const LOGFONTW *)&((const EMREXTCREATEFONTINDIRECTW *)record)->elfw);
		break;
	case EMR_CREATEPALETTE:
		object = CreatePalette(&((const EMRCREATEPALETTE *)record)->lgpl);
		break;
	case EMR_SETPALETTEENTRIES: {
		const EMRSETPALETTEENTRIES *entries = (const EMRSETPALETTEENTRIES *)record;
		if (index < handles)
			SetPaletteEntries(table->objectHandle[index], entries->iStart, entries->cEntries, entries->aPalEntries);
		return TRUE;
	}
	case EMR_RESIZEPALETTE:
		if (index < handles)
			ResizePalette(table->objectHandle[index], record->dParm[1]);
		return TRUE;
	default:
		return FALSE;
	}
	hold(table, handles, index, object);
	return TRUE;
}

static BOOL play_region(HDC dc, HANDLETABLE *table, const ENHMETARECORD *record, UINT handles)
{
	/* The bounds, the size of the region, then the brush of the ones that have it. */
	const DWORD size = record->dParm[4], brush = record->dParm[5];
	const BOOL fill = record->iType == EMR_FILLRGN, frame = record->iType == EMR_FRAMERGN;
	HRGN region = read_region((const RGNDATA *)&record->dParm[frame ? 8 : fill ? 6 : 5], size);
	HGDIOBJ object = !fill && !frame ? NULL : brush & 0x80000000 ? GetStockObject(brush & 0x7fffffff) : brush < handles ? table->objectHandle[brush] : NULL;
	BOOL done = frame ? FrameRgn(dc, region, object, record->dParm[6], record->dParm[7]) : fill ? FillRgn(dc, region, object) :
		record->iType == EMR_INVERTRGN ? InvertRgn(dc, region) : PaintRgn(dc, region);
	DeleteObject(region);
	return done;
}

static BOOL play_figures(HDC dc, const ENHMETARECORD *record)
{
	const LONG *values = (const LONG *)record->dParm;
	const DWORD type = record->iType;
	POINT *points;
	BOOL done;
	switch (type) {
	case EMR_POLYBEZIER:
	case EMR_POLYGON:
	case EMR_POLYLINE:
	case EMR_POLYBEZIERTO:
	case EMR_POLYLINETO:
		return draw_points(dc, type, (const POINT *)((const EMRPOLYLINE *)record)->aptl, ((const EMRPOLYLINE *)record)->cptl);
	case EMR_POLYBEZIER16:
	case EMR_POLYGON16:
	case EMR_POLYLINE16:
	case EMR_POLYBEZIERTO16:
	case EMR_POLYLINETO16:
		points = wide_points(((const EMRPOLYLINE16 *)record)->apts, ((const EMRPOLYLINE16 *)record)->cpts);
		done = points && draw_points(dc, type - (EMR_POLYBEZIER16 - EMR_POLYBEZIER), points, ((const EMRPOLYLINE16 *)record)->cpts);
		gdi_free(points);
		return done;
	case EMR_POLYPOLYLINE:
	case EMR_POLYPOLYGON: {
		const EMRPOLYPOLYLINE *many = (const EMRPOLYPOLYLINE *)record;
		const POINT *first = (const POINT *)(many->aPolyCounts + many->nPolys);
		return type == EMR_POLYPOLYLINE ? PolyPolyline(dc, first, many->aPolyCounts, many->nPolys) :
			PolyPolygon(dc, first, (const INT *)many->aPolyCounts, many->nPolys);
	}
	case EMR_POLYPOLYLINE16:
	case EMR_POLYPOLYGON16: {
		const EMRPOLYPOLYLINE16 *many = (const EMRPOLYPOLYLINE16 *)record;
		points = wide_points((const POINTS *)(many->aPolyCounts + many->nPolys), many->cpts);
		done = points && (type == EMR_POLYPOLYLINE16 ? PolyPolyline(dc, points, many->aPolyCounts, many->nPolys) :
			PolyPolygon(dc, points, (const INT *)many->aPolyCounts, many->nPolys));
		gdi_free(points);
		return done;
	}
	case EMR_POLYDRAW: {
		const EMRPOLYDRAW *draw = (const EMRPOLYDRAW *)record;
		return PolyDraw(dc, (const POINT *)draw->aptl, (const BYTE *)(draw->aptl + draw->cptl), draw->cptl);
	}
	case EMR_POLYDRAW16: {
		const EMRPOLYDRAW16 *draw = (const EMRPOLYDRAW16 *)record;
		points = wide_points(draw->apts, draw->cpts);
		done = points && PolyDraw(dc, points, (const BYTE *)(draw->apts + draw->cpts), draw->cpts);
		gdi_free(points);
		return done;
	}
	case EMR_LINETO: return LineTo(dc, values[0], values[1]);
	case EMR_RECTANGLE: return Rectangle(dc, values[0], values[1], values[2], values[3]);
	case EMR_ELLIPSE: return Ellipse(dc, values[0], values[1], values[2], values[3]);
	case EMR_ROUNDRECT: return RoundRect(dc, values[0], values[1], values[2], values[3], values[4], values[5]);
	case EMR_ARC: return Arc(dc, values[0], values[1], values[2], values[3], values[4], values[5], values[6], values[7]);
	case EMR_ARCTO: return ArcTo(dc, values[0], values[1], values[2], values[3], values[4], values[5], values[6], values[7]);
	case EMR_CHORD: return Chord(dc, values[0], values[1], values[2], values[3], values[4], values[5], values[6], values[7]);
	case EMR_PIE: return Pie(dc, values[0], values[1], values[2], values[3], values[4], values[5], values[6], values[7]);
	case EMR_ANGLEARC: {
		const EMRANGLEARC *arc = (const EMRANGLEARC *)record;
		return AngleArc(dc, arc->ptlCenter.x, arc->ptlCenter.y, arc->nRadius, arc->eStartAngle, arc->eSweepAngle);
	}
	case EMR_FILLPATH: return FillPath(dc);
	case EMR_STROKEPATH: return StrokePath(dc);
	case EMR_STROKEANDFILLPATH: return StrokeAndFillPath(dc);
	case EMR_SETPIXELV: return SetPixelV(dc, values[0], values[1], values[2]);
	case EMR_EXTFLOODFILL: return ExtFloodFill(dc, values[0], values[1], values[2], values[3]);
	case EMR_GRADIENTFILL: {
		const EMRGRADIENTFILL *fill = (const EMRGRADIENTFILL *)record;
		return GdiGradientFill(dc, (TRIVERTEX *)fill->Ver, fill->nVer, (void *)(fill->Ver + fill->nVer), fill->nTri, fill->ulMode);
	}
	}
	/* Records this does not know, colour management's among them, change nothing that is drawn. */
	return TRUE;
}

BOOL WINAPI PlayEnhMetaFileRecord(HDC dc, LPHANDLETABLE table, const ENHMETARECORD *record, UINT handles)
{
	if (!record || !table) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	player *play = CONTAINING_RECORD(table, player, table);
	if (play_mapping(play, dc, record) || play_state(play, dc, record) || play_objects(dc, table, record, handles))
		return TRUE;
	const BYTE *base = (const BYTE *)record;
	switch (record->iType) {
	case EMR_FILLRGN:
	case EMR_FRAMERGN:
	case EMR_INVERTRGN:
	case EMR_PAINTRGN:
		return play_region(dc, table, record, handles);
	case EMR_BITBLT:
	case EMR_STRETCHBLT:
	case EMR_MASKBLT:
	case EMR_ALPHABLEND:
	case EMR_TRANSPARENTBLT:
		return draw_image(dc, record);
	case EMR_PLGBLT:
		return draw_parallelogram(dc, (const EMRPLGBLT *)record);
	case EMR_STRETCHDIBITS: {
		const EMRSTRETCHDIBITS *image = (const EMRSTRETCHDIBITS *)record;
		return StretchDIBits(dc, image->xDest, image->yDest, image->cxDest, image->cyDest, image->xSrc, image->ySrc, image->cxSrc, image->cySrc,
			image->offBitsSrc ? base + image->offBitsSrc : NULL, image->offBmiSrc ? (const BITMAPINFO *)(base + image->offBmiSrc) : NULL, image->iUsageSrc,
			image->dwRop) != GDI_ERROR;
	}
	case EMR_SETDIBITSTODEVICE: {
		const EMRSETDIBITSTODEVICE *image = (const EMRSETDIBITSTODEVICE *)record;
		return SetDIBitsToDevice(dc, image->xDest, image->yDest, image->cxSrc, image->cySrc, image->xSrc, image->ySrc, image->iStartScan, image->cScans,
			base + image->offBitsSrc, (const BITMAPINFO *)(base + image->offBmiSrc), image->iUsageSrc) != 0;
	}
	case EMR_EXTTEXTOUTA:
	case EMR_EXTTEXTOUTW:
		return draw_text(dc, record, &((const EMREXTTEXTOUTW *)record)->emrtext);
	case EMR_POLYTEXTOUTA:
	case EMR_POLYTEXTOUTW: {
		const EMRPOLYTEXTOUTW *many = (const EMRPOLYTEXTOUTW *)record;
		ENHMETARECORD *each = (ENHMETARECORD *)record;
		const DWORD type = record->iType;
		BOOL done = TRUE;
		each->iType = type == EMR_POLYTEXTOUTA ? EMR_EXTTEXTOUTA : EMR_EXTTEXTOUTW;
		for (LONG i = 0; i < many->cStrings; ++i)
			done = draw_text(dc, each, &many->aemrtext[i]) && done;
		each->iType = type;
		return done;
	}
	case EMR_SMALLTEXTOUT:
		return draw_small_text(dc, record);
	}
	return play_figures(dc, record);
}

/* The place of the picture: its frame, in pixels of the device it was made for, over the rectangle, both with the edges they have. */
static void place_picture(player *play, HDC dc, const ENHMETAHEADER *header, const RECT *rect)
{
	XFORM world = identity;
	play->picture = identity;
	if (rect) {
		double left = (double)header->rclFrame.left * header->szlDevice.cx / (header->szlMillimeters.cx * 100.0);
		double top = (double)header->rclFrame.top * header->szlDevice.cy / (header->szlMillimeters.cy * 100.0);
		double width = (double)(header->rclFrame.right - header->rclFrame.left) * header->szlDevice.cx / (header->szlMillimeters.cx * 100.0);
		double height = (double)(header->rclFrame.bottom - header->rclFrame.top) * header->szlDevice.cy / (header->szlMillimeters.cy * 100.0);
		double x = width ? (rect->right - rect->left) / width : 1, y = height ? (rect->bottom - rect->top) / height : 1;
		play->picture.eM11 = (FLOAT)x;
		play->picture.eM22 = (FLOAT)y;
		play->picture.eDx = (FLOAT)(rect->left - left * x);
		play->picture.eDy = (FLOAT)(rect->top - top * y);
	}
	if (GetGraphicsMode(dc) == GM_ADVANCED && GetWorldTransform(dc, &world))
		play->picture = multiply(&play->picture, &world);
}

static void start_state(HDC dc)
{
	SetGraphicsMode(dc, GM_ADVANCED);
	SelectObject(dc, GetStockObject(BLACK_PEN));
	SelectObject(dc, GetStockObject(WHITE_BRUSH));
	SelectObject(dc, GetStockObject(DEVICE_DEFAULT_FONT));
	SetBkMode(dc, OPAQUE);
	SetBkColor(dc, RGB(255, 255, 255));
	SetTextColor(dc, RGB(0, 0, 0));
	SetTextAlign(dc, TA_LEFT | TA_TOP);
	SetROP2(dc, R2_COPYPEN);
	SetPolyFillMode(dc, ALTERNATE);
	SetStretchBltMode(dc, BLACKONWHITE);
	SetArcDirection(dc, AD_COUNTERCLOCKWISE);
	SetBrushOrgEx(dc, 0, 0, NULL);
	MoveToEx(dc, 0, 0, NULL);
}

BOOL WINAPI EnumEnhMetaFile(HDC dc, HENHMETAFILE metafile, ENHMFENUMPROC callback, LPVOID data, const RECT *rect)
{
	UINT size;
	BOOL more = TRUE;
	if (!callback) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	BYTE *bytes = metafile_bytes(metafile, TRUE, &size);
	if (!bytes)
		return FALSE;
	const ENHMETAHEADER *header = (const ENHMETAHEADER *)bytes;
	const UINT handles = header->nHandles ? header->nHandles : 1;
	player *play = gdi_allocate(sizeof *play + handles * sizeof(HGDIOBJ));
	int level = 0;
	if (!play) {
		gdi_free(bytes);
		return FALSE;
	}
	play->table.objectHandle[0] = metafile;
	play->map.mode = MM_TEXT;
	play->map.window.cx = play->map.window.cy = play->map.viewport.cx = play->map.viewport.cy = 1;
	play->map.world = identity;
	play->pixels = *(const SIZE *)&header->szlDevice;
	play->millimetres = *(const SIZE *)&header->szlMillimeters;
	if (dc) {
		level = SaveDC(dc);
		HRGN clip = CreateRectRgn(0, 0, 0, 0);
		if (GetClipRgn(dc, clip) == 1)
			play->clip = clip;
		else
			DeleteObject(clip);
		place_picture(play, dc, header, rect);
		start_state(dc);
		apply_mapping(play, dc);
	}
	for (UINT at = 0; more && at + 8 <= size;) {
		const ENHMETARECORD *record = (const ENHMETARECORD *)(bytes + at);
		if (record->nSize < 8 || record->nSize > size - at)
			break;
		more = callback(dc, &play->table, record, handles, (LPARAM)data);
		if (record->iType == EMR_EOF)
			break;
		at += record->nSize;
	}
	if (dc)
		RestoreDC(dc, level);
	for (UINT i = 1; i < handles; ++i)
		if (play->table.objectHandle[i])
			DeleteObject(play->table.objectHandle[i]);
	while (play->map.saved) {
		mapping *saved = play->map.saved;
		play->map.saved = saved->saved;
		gdi_free(saved);
	}
	if (play->clip)
		DeleteObject(play->clip);
	gdi_free(play);
	gdi_free(bytes);
	return more;
}

static int CALLBACK play_each(HDC dc, HANDLETABLE *table, const ENHMETARECORD *record, int handles, LPARAM data)
{
	return PlayEnhMetaFileRecord(dc, table, record, handles) || TRUE;
}

BOOL WINAPI PlayEnhMetaFile(HDC dc, HENHMETAFILE metafile, const RECT *rect)
{
	if (!dc || !rect) {
		SetLastError(dc ? ERROR_INVALID_PARAMETER : ERROR_INVALID_HANDLE);
		return FALSE;
	}
	return EnumEnhMetaFile(dc, metafile, play_each, NULL, rect);
}
