/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Solid letters: the outlines of a font's glyphs with sides, a back and a front. */
#include "mesh.h"

/* What a point of an outline is between. A smooth one shares the normal of its two sides, the others have one for each. */
enum point_kind { SMOOTH, CORNER, CURVE_STARTS, CURVE_ENDS, CURVE_GOES_ON };

/* A curve is halved this many times at most, whatever deviation is asked for. */
enum { DEEPEST = 10 };

typedef struct {
	D3DXVECTOR2 at;
	enum point_kind kind;
} outline_point;

typedef struct {
	UINT first, count;
} contour;

/* One glyph: its contours and the faces that fill them, whose corners are points. */
typedef struct {
	outline_point *points;
	contour *contours;
	UINT (*faces)[3];
	UINT point_count, point_room, contour_count, contour_room, face_count, face_room;
	float shift;
	BOOL failed;
} glyph;

static void *place_for(glyph *own, void *list, size_t size, UINT count, UINT *room)
{
	if (count < *room)
		return list;
	void *const more = grow(list, (size_t)(*room * 2 + 16) * size);
	if (!more) {
		own->failed = TRUE;
		return list;
	}
	*room = *room * 2 + 16;
	return more;
}

static void add_point(glyph *own, D3DXVECTOR2 at, enum point_kind kind)
{
	own->points = place_for(own, own->points, sizeof *own->points, own->point_count, &own->point_room);
	if (own->failed)
		return;
	own->points[own->point_count++] = (outline_point){at, kind};
	++own->contours[own->contour_count - 1].count;
}

static void add_corners(glyph *own, UINT a, UINT b, UINT c)
{
	own->faces = place_for(own, own->faces, sizeof *own->faces, own->face_count, &own->face_room);
	if (own->failed)
		return;
	own->faces[own->face_count][0] = a;
	own->faces[own->face_count][1] = b;
	own->faces[own->face_count++][2] = c;
}

static void free_glyph(glyph *own)
{
	FREE(own->points);
	FREE(own->contours);
	FREE(own->faces);
}

/* ---- outlines ---- */

static D3DXVECTOR2 middle_of(D3DXVECTOR2 a, D3DXVECTOR2 b)
{
	return (D3DXVECTOR2){(a.x + b.x) / 2, (a.y + b.y) / 2};
}

static D3DXVECTOR2 direction(D3DXVECTOR2 from, D3DXVECTOR2 to)
{
	const float x = to.x - from.x, y = to.y - from.y, length = root(x * x + y * y);
	return length > 0 ? (D3DXVECTOR2){x / length, y / length} : (D3DXVECTOR2){0, 0};
}

static BOOL turns_less(D3DXVECTOR2 a, D3DXVECTOR2 b, float cosine_of)
{
	return a.x * b.x + a.y * b.y > cosine_of;
}
