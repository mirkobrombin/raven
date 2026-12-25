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

/* The points between the ends of a curve: the control point stands for each part that is flat enough. */
static void add_curve(glyph *own, D3DXVECTOR2 from, D3DXVECTOR2 control, D3DXVECTOR2 to, float deviation, UINT depth)
{
	const D3DXVECTOR2 first = middle_of(from, control), second = middle_of(control, to), middle = middle_of(first, second);
	const float x = middle.x - control.x, y = middle.y - control.y;
	if (depth == DEEPEST || root(x * x + y * y) < deviation) {
		add_point(own, control, SMOOTH);
		return;
	}
	add_curve(own, from, first, middle, deviation, depth + 1);
	add_curve(own, middle, second, to, deviation, depth + 1);
}

/* Says what follows a point, and takes the point away when the line through it goes straight on. */
static BOOL go_on(glyph *own, contour *of, UINT at, D3DXVECTOR2 next, BOOL curve)
{
	outline_point *const points = &own->points[of->first], *const point = &points[at];
	if (curve)
		point->kind = point->kind == CORNER ? CURVE_STARTS : CURVE_GOES_ON;
	if (of->count < 2)
		return FALSE;
	outline_point *const before = &points[(at + of->count - 1) % of->count];
	if (!turns_less(direction(before->at, point->at), direction(point->at, next), cosine(D3DXToRadian(0.5f))))
		return FALSE;
	if (point->kind == CURVE_ENDS)
		before->kind = CURVE_ENDS;
	if (before->kind == CURVE_ENDS && curve)
		before->kind = CURVE_GOES_ON;
	--of->count;
	--own->point_count;
	return TRUE;
}

static void close_contour(glyph *own, contour *of)
{
	outline_point *const points = &own->points[of->first];
	if (of->count >= 3) {
		outline_point *const last = &points[of->count - 1];
		if (points->at.x == last->at.x && points->at.y == last->at.y) {
			if (last->kind == CURVE_ENDS)
				points->kind = points->kind == CURVE_STARTS ? CURVE_GOES_ON : CURVE_ENDS;
			--of->count;
			--own->point_count;
		} else {
			go_on(own, of, of->count - 1, points->at, FALSE);
		}
		const BOOL curve = points->kind != CORNER && points->kind != CURVE_ENDS;
		if (points->kind == CURVE_STARTS)
			points->kind = CORNER;
		/* The last point takes the place of the first when that goes. */
		if (go_on(own, of, 0, points[1].at, curve))
			points[0] = points[of->count];
	}
	/* Where a curve meets something at a sharp angle there is a corner after all. */
	D3DXVECTOR2 before = direction(points[of->count - 1].at, points->at);
	for (UINT index = 0; index < of->count; ++index) {
		const D3DXVECTOR2 after = direction(points[index].at, points[(index + 1) % of->count].at);
		enum point_kind *const kind = &points[index].kind;
		if (*kind == CURVE_GOES_ON)
			*kind = turns_less(before, after, 0) ? SMOOTH : CORNER;
		else if ((*kind == CURVE_STARTS || *kind == CURVE_ENDS) && !turns_less(before, after, cosine(D3DXToRadian(45))))
			*kind = CORNER;
		before = after;
	}
}

static D3DXVECTOR2 plain(const POINTFX *point, float scale)
{
	return (D3DXVECTOR2){(point->x.value + point->x.fract / 65536.0f) * scale, (point->y.value + point->y.fract / 65536.0f) * scale};
}
