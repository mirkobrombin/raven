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

static void read_outline(glyph *own, const BYTE *data, DWORD size, float scale, float deviation)
{
	const BYTE *const end = data + size;
	while (!own->failed && (size_t)(end - data) >= sizeof(TTPOLYGONHEADER)) {
		const TTPOLYGONHEADER *const header = (const TTPOLYGONHEADER *)data;
		if (header->cb < sizeof *header || header->cb > (size_t)(end - data))
			return;
		own->contours = place_for(own, own->contours, sizeof *own->contours, own->contour_count, &own->contour_room);
		if (own->failed)
			return;
		contour *const of = &own->contours[own->contour_count++];
		*of = (contour){own->point_count, 0};
		add_point(own, plain(&header->pfxStart, scale), CORNER);
		const BYTE *at = (const BYTE *)(header + 1), *const over = data + header->cb;
		while (!own->failed && (size_t)(over - at) >= offsetof(TTPOLYCURVE, apfx)) {
			const TTPOLYCURVE *const part = (const TTPOLYCURVE *)at;
			const UINT count = part->cpfx;
			const BOOL curve = part->wType != TT_PRIM_LINE && count > 1;
			at = (const BYTE *)&part->apfx[count];
			if (at > over)
				return;
			if (!count)
				continue;
			D3DXVECTOR2 from = own->points[own->point_count - 1].at;
			go_on(own, of, of->count - 1, plain(part->apfx, scale), curve);
			if (!curve) {
				for (UINT index = 0; index < count; ++index)
					add_point(own, plain(&part->apfx[index], scale), CORNER);
				continue;
			}
			/* Between two control points a curve ends and another starts. */
			for (UINT index = 0; index + 1 < count; ++index) {
				const D3DXVECTOR2 control = plain(&part->apfx[index], scale), next = plain(&part->apfx[index + 1], scale);
				const D3DXVECTOR2 to = index + 2 < count ? middle_of(control, next) : next;
				add_curve(own, from, control, to, deviation, 0);
				from = to;
			}
			add_point(own, from, CURVE_ENDS);
		}
		if (!own->failed)
			close_contour(own, of);
		data = over;
	}
}

/* ---- filling ---- */

static float side_of(D3DXVECTOR2 a, D3DXVECTOR2 b, D3DXVECTOR2 c)
{
	return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

static float area_of(const glyph *own, const contour *of)
{
	const outline_point *const points = &own->points[of->first];
	float area = 0;
	for (UINT index = 1; index + 1 < of->count; ++index)
		area += side_of(points[0].at, points[index].at, points[index + 1].at) / 2;
	return area;
}

static BOOL holds(const glyph *own, const contour *of, D3DXVECTOR2 point)
{
	const outline_point *const points = &own->points[of->first];
	BOOL inside = FALSE;
	for (UINT index = 0, before = of->count - 1; index < of->count; before = index++) {
		const D3DXVECTOR2 a = points[index].at, b = points[before].at;
		if ((a.y > point.y) != (b.y > point.y) && point.x < (b.x - a.x) * (point.y - a.y) / (b.y - a.y) + a.x)
			inside = !inside;
	}
	return inside;
}

static BOOL in_corners(D3DXVECTOR2 a, D3DXVECTOR2 b, D3DXVECTOR2 c, D3DXVECTOR2 point)
{
	return side_of(a, b, point) >= 0 && side_of(b, c, point) >= 0 && side_of(c, a, point) >= 0;
}

/* The corner of a ring that a hole's point farthest to the right can be tied to without crossing anything. */
static UINT visible_corner(const outline_point *points, const UINT *ring, UINT count, D3DXVECTOR2 from)
{
	float nearest = 0;
	UINT best = NOWHERE;
	for (UINT index = 0; index < count; ++index) {
		const D3DXVECTOR2 a = points[ring[index]].at, b = points[ring[(index + 1) % count]].at;
		if ((a.y > from.y) == (b.y > from.y) && a.y != from.y && b.y != from.y)
			continue;
		const float x = a.y == b.y ? MIN(a.x, b.x) : a.x + (from.y - a.y) * (b.x - a.x) / (b.y - a.y);
		if (x < from.x || (best != NOWHERE && x >= nearest))
			continue;
		nearest = x;
		best = a.x > b.x ? index : (index + 1) % count;
	}
	if (best == NOWHERE)
		return best;
	/* A corner in the way between them is the one to take, the first of those by the angle. */
	const D3DXVECTOR2 meets = {nearest, from.y}, chosen = points[ring[best]].at;
	const BOOL above = chosen.y > from.y;
	float smallest = -1;
	for (UINT index = 0; index < count; ++index) {
		const D3DXVECTOR2 at = points[ring[index]].at;
		const float slope = at.x > from.x ? (float)fabs(at.y - from.y) / (at.x - from.x) : 0;
		if (at.x <= from.x || (at.x == chosen.x && at.y == chosen.y))
			continue;
		if (!(above ? in_corners(from, meets, chosen, at) : in_corners(from, chosen, meets, at)))
			continue;
		if (side_of(points[ring[(index + count - 1) % count]].at, at, points[ring[(index + 1) % count]].at) > 0)
			continue;
		if (smallest < 0 || slope < smallest) {
			smallest = slope;
			best = index;
		}
	}
	return best;
}

/* Cuts off one corner after the other as long as nothing else of the ring lies in it. */
static void cut_ring(glyph *own, UINT *ring, UINT count)
{
	const outline_point *const points = own->points;
	UINT at = 0, tried = 0;
	while (count > 2 && !own->failed) {
		const UINT before = ring[(at + count - 1) % count], corner = ring[at], after = ring[(at + 1) % count];
		const D3DXVECTOR2 a = points[before].at, b = points[corner].at, c = points[after].at;
		const float side = side_of(a, b, c);
		/* An outline that crosses itself has no such corner at some point, and loses one anyway. */
		BOOL free_of_others = side > 0 || tried > count;
		for (UINT index = 0; side > 0 && tried <= count && free_of_others && index < count; ++index) {
			const D3DXVECTOR2 other = points[ring[index]].at;
			if (memcmp(&other, &a, sizeof a) && memcmp(&other, &b, sizeof b) && memcmp(&other, &c, sizeof c))
				free_of_others = !in_corners(a, b, c, other);
		}
		if (!free_of_others && side) {
			at = (at + 1) % count;
			++tried;
			continue;
		}
		if (side > 0)
			add_corners(own, before, corner, after);
		memmove(&ring[at], &ring[at + 1], (--count - at) * sizeof *ring);
		at = at ? (at - 1) % count : count - 1;
		tried = 0;
	}
}

static void fill_contour(glyph *own, UINT which, const float *areas)
{
	/* Every hole adds its own points and the two ends of its tie once more. */
	UINT *const ring = ALLOC((own->point_count + 2 * own->contour_count) * sizeof *ring);
	BOOL *const done = ALLOC(own->contour_count * sizeof *done);
	const contour *const outer = &own->contours[which];
	UINT count = outer->count;
	if (!ring || !done) {
		own->failed = TRUE;
	} else {
		for (UINT index = 0; index < count; ++index)
			ring[index] = outer->first + (areas[which] > 0 ? index : count - 1 - index);
		for (;;) {
			/* The hole that reaches farthest to the right goes first: no other lies between it and the ring. */
			UINT hole = NOWHERE, start = 0;
			for (UINT index = 0; index < own->contour_count; ++index) {
				const contour *const of = &own->contours[index];
				if (done[index] || of->count < 3 || areas[index] * areas[which] >= 0 || !holds(own, outer, own->points[of->first].at))
					continue;
				BOOL nearer = FALSE;
				for (UINT other = 0; other < own->contour_count && !nearer; ++other)
					nearer = other != which && areas[other] * areas[which] > 0 && fabs(areas[other]) < fabs(areas[which]) &&
						holds(own, &own->contours[other], own->points[of->first].at);
				for (UINT point = of->first; !nearer && point < of->first + of->count; ++point)
					if (hole == NOWHERE || own->points[point].at.x > own->points[start].at.x) {
						hole = index;
						start = point;
					}
			}
			if (hole == NOWHERE)
				break;
			const contour *const of = &own->contours[hole];
			const UINT to = visible_corner(own->points, ring, count, own->points[start].at);
			done[hole] = TRUE;
			if (to == NOWHERE)
				continue;
			memmove(&ring[to + of->count + 2], &ring[to], (count - to) * sizeof *ring);
			for (UINT index = 0; index <= of->count; ++index) {
				const UINT step = index % of->count, first = start - of->first;
				ring[to + 1 + index] = of->first + (areas[hole] < 0 ? first + step : first + of->count - step) % of->count;
			}
			count += of->count + 2;
		}
		cut_ring(own, ring, count);
	}
	FREE(ring);
	FREE(done);
}

/* The largest contour says which way round the outer ones go; the ones the other way are holes. */
static void fill_glyph(glyph *own)
{
	float *const areas = ALLOC(MAX(own->contour_count, 1) * sizeof *areas), largest = 0;
	if (!areas) {
		own->failed = TRUE;
		return;
	}
	for (UINT index = 0; index < own->contour_count; ++index) {
		areas[index] = area_of(own, &own->contours[index]);
		if (fabs(areas[index]) > fabs(largest))
			largest = areas[index];
	}
	for (UINT index = 0; !own->failed && index < own->contour_count; ++index)
		if (own->contours[index].count > 2 && areas[index] * largest > 0)
			fill_contour(own, index, areas);
	FREE(areas);
}

/* ---- the mesh ---- */

static D3DXVECTOR3 side_normal(D3DXVECTOR2 from, D3DXVECTOR2 to)
{
	const D3DXVECTOR2 along = direction(from, to);
	return (D3DXVECTOR3){-along.y, along.x, 0};
}

static void put_vertex(shape_vertex **to, D3DXVECTOR2 at, float shift, float z, D3DXVECTOR3 normal)
{
	*(*to)++ = (shape_vertex){{at.x + shift, at.y, z}, normal};
}

/* The sides around one contour. Without a place to write to it only counts the vertices. */
static UINT put_sides(const glyph *own, const contour *of, float extrusion, shape *to, shape_vertex **vertex, WORD **face)
{
	const outline_point *const points = &own->points[of->first];
	shape_vertex spare[4], *place;
	UINT count = 0;
	for (UINT index = 0; index < of->count; ++index) {
		const outline_point *const before = &points[(index + of->count - 1) % of->count], *const own_point = &points[index];
		const outline_point *const next = &points[(index + 1) % of->count], *const later = &points[(index + 2) % of->count];
		const UINT first = to ? (UINT)(*vertex - to->vertices) : 0;
		const D3DXVECTOR3 normal = own_point->kind == SMOOTH ? side_normal(before->at, next->at) :
			own_point->kind == CURVE_STARTS ? side_normal(before->at, own_point->at) : side_normal(own_point->at, next->at);
		shape_vertex **const at = to ? vertex : &place;
		place = spare;
		put_vertex(at, own_point->at, own->shift, 0, normal);
		put_vertex(at, own_point->at, own->shift, -extrusion, normal);
		count += 2;
		if (own_point->kind != SMOOTH && next->kind != SMOOTH && next->kind != CURVE_ENDS) {
			/* A flat side has its four corners to itself. */
			put_vertex(at, next->at, own->shift, -extrusion, normal);
			put_vertex(at, next->at, own->shift, 0, normal);
			count += 2;
			if (to) {
				put_face(face, first, first + 2, first + 1);
				put_face(face, first, first + 3, first + 2);
			}
			continue;
		}
		if (next->kind != SMOOTH) {
			const D3DXVECTOR3 last = next->kind == CURVE_ENDS ? side_normal(next->at, later->at) : side_normal(own_point->at, next->at);
			put_vertex(at, next->at, own->shift, 0, last);
			put_vertex(at, next->at, own->shift, -extrusion, last);
			count += 2;
		}
		if (to) {
			put_face(face, first, first + 3, first + 1);
			put_face(face, first, first + 2, first + 3);
		}
	}
	/* A contour that starts smooth ends at its first two vertices, once more. */
	if (points->kind == SMOOTH) {
		if (to) {
			const shape_vertex *const start = *vertex - count;
			*(*vertex)++ = start[0];
			*(*vertex)++ = start[1];
		}
		count += 2;
	}
	return count;
}

static void put_glyph(const glyph *own, float extrusion, shape *to, shape_vertex **vertex, WORD **face)
{
	for (UINT index = 0; index < own->contour_count; ++index)
		put_sides(own, &own->contours[index], extrusion, to, vertex, face);
	for (UINT front = 0; front < 2; ++front) {
		/* Letters without a thickness are seen from one side only. */
		const BOOL turned = front && extrusion != 0;
		const UINT first = (UINT)(*vertex - to->vertices);
		for (UINT index = 0; index < own->point_count; ++index)
			put_vertex(vertex, own->points[index].at, own->shift, front ? -extrusion : 0, (D3DXVECTOR3){0, 0, turned ? -1 : 1});
		for (UINT index = 0; index < own->face_count; ++index) {
			const UINT *const of = own->faces[index];
			put_face(face, first + of[0], first + of[turned ? 2 : 1], first + of[turned ? 1 : 2]);
		}
	}
}

static HRESULT load_glyph(HDC dc, WCHAR letter, float scale, float deviation, float *shift, glyph *own, GLYPHMETRICSFLOAT *measures)
{
	static const MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
	GLYPHMETRICS known;
	const DWORD size = GetGlyphOutlineW(dc, letter, GGO_NATIVE, &known, 0, NULL, &same);
	if (size == GDI_ERROR)
		return E_FAIL;
	own->shift = *shift;
	*shift += known.gmCellIncX * scale;
	if (measures)
		*measures = (GLYPHMETRICSFLOAT){known.gmBlackBoxX * scale, known.gmBlackBoxY * scale,
			{known.gmptGlyphOrigin.x * scale, known.gmptGlyphOrigin.y * scale}, known.gmCellIncX * scale, known.gmCellIncY * scale};
	if (!size)
		return D3D_OK;
	BYTE *const data = ALLOC(size);
	if (!data)
		return E_OUTOFMEMORY;
	const DWORD read = GetGlyphOutlineW(dc, letter, GGO_NATIVE, &known, size, data, &same);
	if (read != GDI_ERROR) {
		read_outline(own, data, MIN(read, size), scale, deviation);
		if (!own->failed)
			fill_glyph(own);
	}
	FREE(data);
	return read == GDI_ERROR ? E_FAIL : own->failed ? E_OUTOFMEMORY : D3D_OK;
}

/* The same font as large as its own grid, where nothing of the outlines is rounded. */
static HFONT grid_font(HDC dc, float *scale)
{
	OUTLINETEXTMETRICW measures;
	LOGFONTW font;
	measures.otmSize = sizeof measures;
	if (!GetObjectW(GetCurrentObject(dc, OBJ_FONT), sizeof font, &font) || !GetOutlineTextMetricsW(dc, sizeof measures, &measures) || !measures.otmEMSquare)
		return NULL;
	*scale = 1.0f / measures.otmEMSquare;
	font.lfHeight = (LONG)measures.otmEMSquare;
	font.lfWidth = 0;
	return CreateFontIndirectW(&font);
}

HRESULT WINAPI D3DXCreateTextW(IDirect3DDevice9 *device, HDC dc, const WCHAR *text, float deviation, float extrusion, ID3DXMesh **out,
	ID3DXBuffer **adjacency, GLYPHMETRICSFLOAT *measures)
{
	UINT vertices = 0, faces = 0;
	float scale, shift = 0;
	if (!device || !dc || !text || !*text || deviation < 0 || extrusion < 0 || !out)
		return D3DERR_INVALIDCALL;
	const UINT length = (UINT)lstrlenW(text);
	const HFONT font = grid_font(dc, &scale);
	glyph *const glyphs = ALLOC(length * sizeof *glyphs);
	HRESULT result = !font ? D3DERR_INVALIDCALL : !glyphs ? E_OUTOFMEMORY : D3D_OK;
	if (SUCCEEDED(result)) {
		const HGDIOBJ before = SelectObject(dc, font);
		for (UINT index = 0; SUCCEEDED(result) && index < length; ++index)
			result = load_glyph(dc, text[index], scale, deviation ? deviation : scale, &shift, &glyphs[index], measures ? &measures[index] : NULL);
		SelectObject(dc, before);
	}
	for (UINT index = 0; SUCCEEDED(result) && index < length; ++index) {
		const glyph *const own = &glyphs[index];
		for (UINT of = 0; of < own->contour_count; ++of)
			vertices += put_sides(own, &own->contours[of], extrusion, NULL, NULL, NULL);
		vertices += own->point_count * 2;
		faces += (own->point_count + own->face_count) * 2;
	}
	/* The faces are of 16 bits, and a text of spaces has none. */
	if (SUCCEEDED(result) && (!faces || vertices > 0xffff))
		result = D3DERR_INVALIDCALL;
	if (SUCCEEDED(result)) {
		shape own;
		if (start_shape(&own, device, faces, vertices)) {
			shape_vertex *vertex = own.vertices;
			WORD *face = own.faces;
			for (UINT index = 0; index < length; ++index)
				put_glyph(&glyphs[index], extrusion, &own, &vertex, &face);
		}
		result = end_shape(&own, out, adjacency);
	}
	for (UINT index = 0; glyphs && index < length; ++index)
		free_glyph(&glyphs[index]);
	FREE(glyphs);
	if (font)
		DeleteObject(font);
	return result;
}

HRESULT WINAPI D3DXCreateTextA(IDirect3DDevice9 *device, HDC dc, const char *text, float deviation, float extrusion, ID3DXMesh **out,
	ID3DXBuffer **adjacency, GLYPHMETRICSFLOAT *measures)
{
	if (!text)
		return D3DERR_INVALIDCALL;
	WCHAR *const wide = wide_text(text);
	const HRESULT result = wide ? D3DXCreateTextW(device, dc, wide, deviation, extrusion, out, adjacency, measures) : E_OUTOFMEMORY;
	FREE(wide);
	return result;
}
