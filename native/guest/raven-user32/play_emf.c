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
