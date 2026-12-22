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
