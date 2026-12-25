/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Surfaces cut into triangles: patches of control points, and meshes whose faces bend with their normals. */
#include "mesh.h"

enum { MOST_DEGREE = 5, MOST_CORNERS = (MOST_DEGREE + 1) * (MOST_DEGREE + 1) };

/* ---- patches ---- */

/* The control points one place of a surface depends on: how much each counts there, and in the slopes along both ways. */
typedef struct {
	UINT count, points[MOST_CORNERS];
	float value[MOST_CORNERS], across[MOST_CORNERS], down[MOST_CORNERS];
	float u, v;
} blend;

/* Control points read through their declaration, and the mesh the surface goes to. */
typedef struct {
	IDirect3DVertexBuffer9 *buffer;
	ID3DXMesh *mesh;
	const D3DVERTEXELEMENT9 *source;
	D3DVERTEXELEMENT9 target[MAX_FVF_DECL_SIZE];
	const BYTE *points;
	BYTE *vertices;
	UINT point_size, point_count, vertex_size;
} patch;

/* A vertex of control points has no room for what the tessellator makes by itself. */
static UINT source_size(const D3DVERTEXELEMENT9 *list)
{
	UINT size = 0;
	for (; list->Stream != 0xff; ++list)
		if (list->Method != D3DDECLMETHOD_UV && list->Method != D3DDECLMETHOD_LOOKUPPRESAMPLED)
			size = MAX(size, list->Offset + element_size(list->Type));
	return size;
}

static HRESULT open_patch(patch *own, IDirect3DVertexBuffer9 *buffer, const D3DVERTEXELEMENT9 *source, ID3DXMesh *mesh, UINT last, DWORD faces, DWORD vertices)
{
	D3DVERTEXBUFFER_DESC desc;
	*own = (patch){.buffer = buffer, .mesh = mesh, .source = source, .point_size = source_size(source)};
	HRESULT result = IDirect3DVertexBuffer9_GetDesc(buffer, &desc);
	if (FAILED(result))
		return result;
	if (!own->point_size || last >= desc.Size / own->point_size || mesh->lpVtbl->GetNumFaces(mesh) < faces || mesh->lpVtbl->GetNumVertices(mesh) < vertices)
		return D3DERR_INVALIDCALL;
	own->vertex_size = mesh->lpVtbl->GetNumBytesPerVertex(mesh);
	if (FAILED(result = mesh->lpVtbl->GetDeclaration(mesh, own->target)) ||
		FAILED(result = IDirect3DVertexBuffer9_Lock(buffer, 0, 0, (void **)&own->points, D3DLOCK_READONLY)))
		return result;
	if (FAILED(result = mesh->lpVtbl->LockVertexBuffer(mesh, 0, (void **)&own->vertices)))
		IDirect3DVertexBuffer9_Unlock(buffer);
	return result;
}

static void close_patch(const patch *own)
{
	own->mesh->lpVtbl->UnlockVertexBuffer(own->mesh);
	IDirect3DVertexBuffer9_Unlock(own->buffer);
}

static void sum_up(const patch *own, const D3DVERTEXELEMENT9 *element, const blend *of, const float *weights, D3DXVECTOR4 *out)
{
	*out = (D3DXVECTOR4){0, 0, 0, 0};
	for (UINT index = 0; index < of->count; ++index) {
		D3DXVECTOR4 one;
		read_element(own->points + (size_t)of->points[index] * own->point_size + element->Offset, element->Type, &one);
		out->x += one.x * weights[index];
		out->y += one.y * weights[index];
		out->z += one.z * weights[index];
		out->w += one.w * weights[index];
	}
}

/* Each element as its method says: between the control points, along the surface there, across it, or the place itself. */
static void put_place(const patch *own, UINT vertex, const blend *of)
{
	for (const D3DVERTEXELEMENT9 *element = own->source; element->Stream != 0xff; ++element) {
		const D3DVERTEXELEMENT9 *const target = find_element(own->target, element->Usage, element->UsageIndex);
		D3DXVECTOR4 value, other;
		if (!target)
			continue;
		switch (element->Method) {
		case D3DDECLMETHOD_UV:
			value = (D3DXVECTOR4){of->u, of->v, 0, 1};
			break;
		case D3DDECLMETHOD_PARTIALU:
		case D3DDECLMETHOD_PARTIALV:
		case D3DDECLMETHOD_CROSSUV:
			sum_up(own, element, of, element->Method == D3DDECLMETHOD_PARTIALV ? of->down : of->across, &value);
			if (element->Method == D3DDECLMETHOD_CROSSUV) {
				sum_up(own, element, of, of->down, &other);
				value = (D3DXVECTOR4){value.y * other.z - value.z * other.y, value.z * other.x - value.x * other.z, value.x * other.y - value.y * other.x, 0};
			}
			value.w = 0;
			D3DXVec4Normalize(&value, &value);
			value.w = 1;
			break;
		default:
			sum_up(own, element, of, of->value, &value);
		}
		write_element(own->vertices + (size_t)vertex * own->vertex_size + target->Offset, target->Type, &value);
	}
}

/* How much each point of one span of a curve counts at a place in it, and in its slope there. */
static void curve_weights(D3DBASISTYPE basis, UINT degree, float at, float value[MOST_DEGREE + 1], float slope[MOST_DEGREE + 1])
{
	if (basis == D3DBASIS_INTERPOLATE) {
		const float square = at * at, cube = square * at;
		const float values[] = {(-cube + 2 * square - at) / 2, (3 * cube - 5 * square + 2) / 2, (-3 * cube + 4 * square + at) / 2, (cube - square) / 2};
		const float slopes[] = {(-3 * square + 4 * at - 1) / 2, (9 * square - 10 * at) / 2, (-9 * square + 8 * at + 1) / 2, (3 * square - 2 * at) / 2};
		memcpy(value, values, sizeof values);
		memcpy(slope, slopes, sizeof slopes);
		return;
	}
	/* Each degree is made of the one below it, whose differences are the slope. */
	value[0] = 1;
	for (UINT up_to = 1; up_to <= degree; ++up_to) {
		float before = 0;
		for (UINT index = 0; index <= up_to; ++index) {
			const float own = index < up_to ? value[index] : 0;
			const float rising = basis == D3DBASIS_BEZIER ? at : (at + up_to - index) / up_to;
			const float falling = basis == D3DBASIS_BEZIER ? 1 - at : (index + 1 - at) / up_to;
			slope[index] = before - own;
			value[index] = rising * before + falling * own;
			before = own;
		}
	}
}

static BOOL is_degree(D3DDEGREETYPE degree)
{
	return degree == D3DDEGREE_LINEAR || degree == D3DDEGREE_QUADRATIC || degree == D3DDEGREE_CUBIC || degree == D3DDEGREE_QUINTIC;
}

/* Where a vertex of an edge goes that is cut less often than the inside: onto the nearest of the edge's own. */
static float on_edge(UINT index, UINT count, float segments)
{
	const float own = MAX(segments, 1);
	return MIN((float)floor(index * own / count + 0.5f) / own, 1);
}

static UINT span_count(const D3DRECTPATCH_INFO *info, UINT width)
{
	const UINT degree = info->Degree;
	if (info->Basis == D3DBASIS_BEZIER)
		return (width - 1) % degree || width <= degree ? 0 : (width - 1) / degree;
	return width > degree ? width - degree : 0;
}

HRESULT WINAPI D3DXTessellateRectPatch(IDirect3DVertexBuffer9 *buffer, const float *segments, const D3DVERTEXELEMENT9 *declaration,
	const D3DRECTPATCH_INFO *info, ID3DXMesh *mesh)
{
	DWORD faces, vertices, *indices;
	patch own;
	if (!buffer || !segments || !declaration || !info || !mesh)
		return D3DERR_INVALIDCALL;
	if (!is_degree(info->Degree) || (UINT)info->Basis > D3DBASIS_INTERPOLATE || (info->Basis == D3DBASIS_INTERPOLATE && info->Degree != D3DDEGREE_CUBIC))
		return E_INVALIDARG;
	const UINT wide_spans = span_count(info, info->Width), high_spans = span_count(info, info->Height), step = info->Basis == D3DBASIS_BEZIER ? info->Degree : 1;
	if (!wide_spans || !high_spans || FAILED(D3DXRectPatchSize(segments, &faces, &vertices)) || !faces)
		return D3DERR_INVALIDCALL;
	const float most_across = MAX(segments[0], segments[2]), most_down = MAX(segments[1], segments[3]);
	const UINT across = (UINT)ceil(most_across), down = (UINT)ceil(most_down);
	const UINT last = (info->StartVertexOffsetHeight + info->Height - 1) * info->Stride + info->StartVertexOffsetWidth + info->Width - 1;
	HRESULT result = open_patch(&own, buffer, declaration, mesh, last, faces, vertices);
	if (FAILED(result))
		return result;
	for (UINT row = 0; row <= down; ++row) {
		for (UINT column = 0; column <= across; ++column) {
			float wide[MOST_DEGREE + 1], wide_slope[MOST_DEGREE + 1], high[MOST_DEGREE + 1], high_slope[MOST_DEGREE + 1];
			blend place = {.u = MIN(column / most_across, 1), .v = MIN(row / most_down, 1)};
			if (!row || row == down)
				place.u = on_edge(column, across, segments[row ? 2 : 0]);
			if (!column || column == across)
				place.v = on_edge(row, down, segments[column ? 3 : 1]);
			const UINT wide_span = MIN((UINT)(place.u * wide_spans), wide_spans - 1), high_span = MIN((UINT)(place.v * high_spans), high_spans - 1);
			curve_weights(info->Basis, info->Degree, place.u * wide_spans - wide_span, wide, wide_slope);
			curve_weights(info->Basis, info->Degree, place.v * high_spans - high_span, high, high_slope);
			for (UINT y = 0; y <= (UINT)info->Degree; ++y)
				for (UINT x = 0; x <= (UINT)info->Degree; ++x) {
					place.points[place.count] = (info->StartVertexOffsetHeight + high_span * step + y) * info->Stride + info->StartVertexOffsetWidth + wide_span * step + x;
					place.value[place.count] = wide[x] * high[y];
					place.across[place.count] = wide_slope[x] * high[y];
					place.down[place.count++] = wide[x] * high_slope[y];
				}
			put_place(&own, row * (across + 1) + column, &place);
		}
	}
	close_patch(&own);
	/* What the mesh has more than the patch fills stays as it is. */
	if (!(indices = read_indices((ID3DXBaseMesh *)mesh)))
		return E_OUTOFMEMORY;
	DWORD *to = indices;
	for (UINT column = 0; column < across; ++column)
		for (UINT row = 0; row < down; ++row, to += 6) {
			const DWORD first = row * (across + 1) + column, below = first + across + 1;
			const DWORD corners[] = {first, first + 1, below, first + 1, below + 1, below};
			memcpy(to, corners, sizeof corners);
		}
	result = write_indices((ID3DXBaseMesh *)mesh, indices);
	FREE(indices);
	return result;
}

static float power(float base, UINT times)
{
	float out = 1;
	while (times--)
		out *= base;
	return out;
}

/* The points of a triangle lie in rows from its top, C, to its base from A to B. */
static void triangle_weights(UINT degree, float a, float b, float c, blend *out)
{
	static const float factorials[] = {1, 1, 2, 6, 24, 120};
	for (UINT row = 0; row <= degree; ++row)
		for (UINT place = 0; place <= row; ++place) {
			const UINT of_a = row - place, of_b = place, of_c = degree - row;
			const float ways = factorials[degree] / (factorials[of_a] * factorials[of_b] * factorials[of_c]);
			const float pa = power(a, of_a), pb = power(b, of_b), pc = power(c, of_c);
			const float by_a = of_a ? of_a * power(a, of_a - 1) * pb * pc : 0, by_b = of_b ? of_b * power(b, of_b - 1) * pa * pc : 0;
			const float by_c = of_c ? of_c * power(c, of_c - 1) * pa * pb : 0;
			out->value[out->count] = ways * pa * pb * pc;
			out->across[out->count] = ways * (by_b - by_a);
			out->down[out->count] = ways * (by_a - by_c);
			++out->count;
		}
}

HRESULT WINAPI D3DXTessellateTriPatch(IDirect3DVertexBuffer9 *buffer, const float *segments, const D3DVERTEXELEMENT9 *declaration,
	const D3DTRIPATCH_INFO *info, ID3DXMesh *mesh)
{
	DWORD faces, vertices, *indices;
	patch own;
	if (!buffer || !segments || !declaration || !info || !mesh)
		return D3DERR_INVALIDCALL;
	if (!is_degree(info->Degree) || info->Basis != D3DBASIS_BEZIER || info->NumVertices != (UINT)(info->Degree + 1) * (info->Degree + 2) / 2)
		return E_INVALIDARG;
	for (const D3DVERTEXELEMENT9 *element = declaration; element->Stream != 0xff; ++element)
		if (element->Method == D3DDECLMETHOD_PARTIALU || element->Method == D3DDECLMETHOD_PARTIALV)
			return E_INVALIDARG;
	if (FAILED(D3DXTriPatchSize(segments, &faces, &vertices)) || !faces)
		return D3DERR_INVALIDCALL;
	const UINT side = (UINT)ceil(MAX(segments[0], MAX(segments[1], segments[2])));
	HRESULT result = open_patch(&own, buffer, declaration, mesh, info->StartVertexOffset + info->NumVertices - 1, faces, vertices);
	if (FAILED(result))
		return result;
	for (UINT row = 0, vertex = 0; row <= side; ++row)
		for (UINT column = 0; column <= side - row; ++column, ++vertex) {
			float b = (float)column / side, c = (float)row / side;
			/* The edges are, in the order of their segments, the one from B to C, the base, and the one from A to C. */
			if (!row) {
				b = on_edge(column, side, segments[1]);
			} else if (!column) {
				c = on_edge(row, side, segments[2]);
			} else if (column == side - row) {
				c = on_edge(row, side, segments[0]);
				b = 1 - c;
			}
			blend place = {.u = b, .v = 1 - c};
			triangle_weights(info->Degree, 1 - b - c, b, c, &place);
			for (UINT index = 0; index < place.count; ++index)
				place.points[index] = info->StartVertexOffset + index;
			put_place(&own, vertex, &place);
		}
	close_patch(&own);
	if (!(indices = read_indices((ID3DXBaseMesh *)mesh)))
		return E_OUTOFMEMORY;
	DWORD *to = indices;
	for (UINT row = 0, first = 0; row < side; first += side - row++ + 1)
		for (UINT column = 0; column < side - row; ++column) {
			const DWORD own_vertex = first + column, above = first + side - row + 1 + column;
			*to++ = own_vertex;
			*to++ = above;
			*to++ = own_vertex + 1;
			if (column + 1 == side - row)
				continue;
			*to++ = above;
			*to++ = above + 1;
			*to++ = own_vertex + 1;
		}
	result = write_indices((ID3DXBaseMesh *)mesh, indices);
	FREE(indices);
	return result;
}

/* ---- faces that bend with their normals ---- */

typedef struct {
	const D3DVERTEXELEMENT9 *elements;
	const BYTE *from;
	BYTE *to;
	UINT size, most;       /* bytes of a vertex, segments of an edge */
	float segments;
	BOOL quadratic;
	DWORD count;           /* vertices made so far */
	DWORD *points;         /* which vertices lie at one place, by the first of them */
} bender;

/* The control points of a face: ten for the position and six for the normal. */
typedef struct {
	const BYTE *corners[3];
	D3DXVECTOR3 place[3], edges[3][2], middle, normal[3], between[3];
} bent_face;

static D3DXVECTOR3 weighted(const D3DXVECTOR3 *const vectors[], const float *weights, UINT count)
{
	D3DXVECTOR3 out = {0, 0, 0};
	for (UINT index = 0; index < count; ++index) {
		out.x += vectors[index]->x * weights[index];
		out.y += vectors[index]->y * weights[index];
		out.z += vectors[index]->z * weights[index];
	}
	return out;
}

/* A third of the way from one corner to another, brought down into the plane of the first one's normal. */
static D3DXVECTOR3 toward(D3DXVECTOR3 from, D3DXVECTOR3 to, D3DXVECTOR3 normal)
{
	const float height = (to.x - from.x) * normal.x + (to.y - from.y) * normal.y + (to.z - from.z) * normal.z;
	return (D3DXVECTOR3){(2 * from.x + to.x - height * normal.x) / 3, (2 * from.y + to.y - height * normal.y) / 3, (2 * from.z + to.z - height * normal.z) / 3};
}

static void bend(const bender *own, const DWORD corners[3], bent_face *out)
{
	const D3DVERTEXELEMENT9 *const place = find_element(own->elements, D3DDECLUSAGE_POSITION, 0), *const normal = find_element(own->elements, D3DDECLUSAGE_NORMAL, 0);
	for (UINT index = 0; index < 3; ++index) {
		D3DXVECTOR4 value;
		out->corners[index] = own->from + (size_t)corners[index] * own->size;
		read_element(out->corners[index] + place->Offset, place->Type, &value);
		out->place[index] = (D3DXVECTOR3){value.x, value.y, value.z};
		read_element(out->corners[index] + normal->Offset, normal->Type, &value);
		out->normal[index] = (D3DXVECTOR3){value.x, value.y, value.z};
	}
	const D3DXVECTOR3 *all[9];
	for (UINT index = 0; index < 3; ++index) {
		const UINT next = (index + 1) % 3;
		const D3DXVECTOR3 a = out->place[index], b = out->place[next], n = out->normal[index], m = out->normal[next];
		const D3DXVECTOR3 along = {b.x - a.x, b.y - a.y, b.z - a.z}, sum = {n.x + m.x, n.y + m.y, n.z + m.z};
		const float square = D3DXVec3Dot(&along, &along), part = square > 0 ? 2 * D3DXVec3Dot(&along, &sum) / square : 0;
		out->edges[index][0] = toward(a, b, n);
		out->edges[index][1] = toward(b, a, m);
		out->between[index] = (D3DXVECTOR3){(sum.x - part * along.x) / 2, (sum.y - part * along.y) / 2, (sum.z - part * along.z) / 2};
		all[index * 2] = &out->edges[index][0];
		all[index * 2 + 1] = &out->edges[index][1];
		all[6 + index] = &out->place[index];
	}
	/* The middle lies half as far beyond the mean of the edges' points as that is from the mean of the corners. */
	static const float weights[] = {0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, -1.0f / 6, -1.0f / 6, -1.0f / 6};
	out->middle = weighted(all, weights, 9);
}

/* One more vertex at a place of a face, given by the share each corner has in it. */
static DWORD put_bent(bender *own, const bent_face *of, const float share[3])
{
	const DWORD made = own->count++;
	BYTE *const to = own->to + (size_t)made * own->size;
	const float a = share[0], b = share[1], c = share[2];
	for (const D3DVERTEXELEMENT9 *element = own->elements; element->Stream != 0xff; ++element) {
		D3DXVECTOR4 value = {0, 0, 0, 0};
		for (UINT index = 0; index < 3; ++index) {
			D3DXVECTOR4 one;
			read_element(of->corners[index] + element->Offset, element->Type, &one);
			value = (D3DXVECTOR4){value.x + one.x * share[index], value.y + one.y * share[index], value.z + one.z * share[index], value.w + one.w * share[index]};
		}
		if (!element->UsageIndex && element->Usage == D3DDECLUSAGE_POSITION) {
			const D3DXVECTOR3 *const points[] = {&of->place[0], &of->place[1], &of->place[2], &of->edges[0][0], &of->edges[0][1], &of->edges[1][0],
				&of->edges[1][1], &of->edges[2][0], &of->edges[2][1], &of->middle};
			const float weights[] = {a * a * a, b * b * b, c * c * c, 3 * a * a * b, 3 * a * b * b, 3 * b * b * c, 3 * b * c * c, 3 * c * c * a, 3 * c * a * a, 6 * a * b * c};
			const D3DXVECTOR3 place = weighted(points, weights, 10);
			value = (D3DXVECTOR4){place.x, place.y, place.z, 1};
		} else if (own->quadratic && !element->UsageIndex && element->Usage == D3DDECLUSAGE_NORMAL) {
			const D3DXVECTOR3 *const points[] = {&of->normal[0], &of->normal[1], &of->normal[2], &of->between[0], &of->between[1], &of->between[2]};
			const float weights[] = {a * a, b * b, c * c, 2 * a * b, 2 * b * c, 2 * c * a};
			const D3DXVECTOR3 normal = weighted(points, weights, 6);
			value = (D3DXVECTOR4){normal.x, normal.y, normal.z, value.w};
		}
		write_element(to + element->Offset, element->Type, &value);
	}
	own->points[made] = made;
	return made;
}

/* The vertices of a face lie in rows, from its first corner to the edge between the others. */
static UINT row_place(UINT row, UINT column)
{
	return row * (row + 1) / 2 + column;
}

/* The vertex a number of steps from the first corner of an edge. */
static UINT edge_place(UINT most, UINT edge, UINT step)
{
	return edge == 0 ? row_place(step, 0) : edge == 1 ? row_place(most, step) : row_place(most - step, most - step);
}

/* `vertices` has the rows of every face, one after the other. */
static void bend_face(bender *own, const DWORD *corners, const DWORD *adjacency, UINT face, DWORD *vertices)
{
	const UINT most = own->most, each = row_place(most + 1, 0);
	DWORD *const rows = vertices + (size_t)face * each;
	const DWORD *const mine = &corners[face * 3];
	bent_face shape;
	bend(own, mine, &shape);
	for (UINT index = 0; index < each; ++index)
		rows[index] = NOWHERE;
	for (UINT edge = 0; edge < 3; ++edge)
		rows[edge_place(most, edge, 0)] = mine[edge];
	/* Along an edge the vertices are those a face before this one has made, if it has the same corners there. */
	DWORD same[3 * 64];
	memset(same, 0xff, sizeof same);
	for (UINT edge = 0; adjacency && edge < 3; ++edge) {
		const DWORD other = adjacency[face * 3 + edge];
		if (other >= face)
			continue;
		UINT theirs = 0;
		while (theirs < 3 && adjacency[other * 3 + theirs] != face)
			++theirs;
		if (theirs == 3)
			continue;
		const DWORD *const across = &corners[other * 3];
		const BOOL shared = across[theirs] == mine[(edge + 1) % 3] && across[(theirs + 1) % 3] == mine[edge];
		for (UINT step = 1; step < most; ++step) {
			const DWORD found = vertices[(size_t)other * each + edge_place(most, theirs, most - step)];
			if (shared)
				rows[edge_place(most, edge, step)] = found;
			else if (step < 64)
				same[edge * 64 + step] = found;
		}
	}
	for (UINT row = 1; row <= most; ++row)
		for (UINT column = 0; column <= row; ++column) {
			DWORD *const to = &rows[row_place(row, column)];
			if (*to != NOWHERE)
				continue;
			/* With a part of a segment over, that lies toward the second corner. */
			const float a = MIN((most - row) / own->segments, 1), c = MIN(column / own->segments, 1 - a);
			*to = put_bent(own, &shape, (const float[]){a, 1 - a - c, c});
		}
	for (UINT edge = 0; edge < 3; ++edge)
		for (UINT step = 1; step < MIN(most, 64); ++step)
			if (same[edge * 64 + step] != NOWHERE)
				own->points[rows[edge_place(most, edge, step)]] = own->points[same[edge * 64 + step]];
}

static void put_rows(const DWORD *rows, UINT most, DWORD *to)
{
	for (UINT row = 0; row < most; ++row)
		for (UINT column = 0; column <= row; ++column) {
			const DWORD own = rows[row_place(row, column)], next = rows[row_place(row + 1, column + 1)];
			*to++ = own;
			*to++ = rows[row_place(row + 1, column)];
			*to++ = next;
			if (column == row)
				continue;
			*to++ = own;
			*to++ = next;
			*to++ = rows[row_place(row, column + 1)];
		}
}

HRESULT WINAPI D3DXTessellateNPatches(ID3DXMesh *in, const DWORD *adjacency, float segments, BOOL quadratic, ID3DXMesh **out, ID3DXBuffer **adjacency_out)
{
	D3DVERTEXELEMENT9 elements[MAX_FVF_DECL_SIZE];
	IDirect3DDevice9 *device = NULL;
	ID3DXMesh *made = NULL;
	ID3DXBuffer *joined = NULL;
	if (!in || !out || !(segments >= 1) || segments > 1024 || FAILED(in->lpVtbl->GetDeclaration(in, elements)) || !find_element(elements, D3DDECLUSAGE_POSITION, 0) ||
		!find_element(elements, D3DDECLUSAGE_NORMAL, 0))
		return D3DERR_INVALIDCALL;
	const DWORD faces = in->lpVtbl->GetNumFaces(in), vertices = in->lpVtbl->GetNumVertices(in);
	const UINT most = (UINT)ceil(segments), each = row_place(most + 1, 0), cut = most * most;
	const size_t room = vertices + (size_t)faces * (each - 3);
	if (!faces || room > 0x7fffffff / 64 || (size_t)faces * cut > 0x7fffffff / 64)
		return D3DERR_INVALIDCALL;
	bender own = {.elements = elements, .size = in->lpVtbl->GetNumBytesPerVertex(in), .most = most, .segments = segments, .quadratic = quadratic, .count = vertices};
	DWORD *const corners = read_indices((ID3DXBaseMesh *)in), *const rows = ALLOC((size_t)faces * each * sizeof *rows);
	DWORD *const indices = ALLOC((size_t)faces * cut * 3 * sizeof *indices), *attributes = NULL, *from = NULL;
	own.points = ALLOC(room * sizeof *own.points);
	own.to = ALLOC(room * own.size);
	HRESULT result = corners && rows && indices && own.points && own.to ? D3D_OK : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && adjacency)
		result = in->lpVtbl->ConvertAdjacencyToPointReps(in, adjacency, own.points);
	for (DWORD index = 0; SUCCEEDED(result) && !adjacency && index < vertices; ++index)
		own.points[index] = index;
	if (SUCCEEDED(result) && SUCCEEDED(result = in->lpVtbl->LockVertexBuffer(in, D3DLOCK_READONLY, (void **)&own.from))) {
		memcpy(own.to, own.from, (size_t)vertices * own.size);
		for (DWORD face = 0; face < faces; ++face) {
			bend_face(&own, corners, adjacency, face, rows);
			put_rows(rows + (size_t)face * each, most, indices + (size_t)face * cut * 3);
		}
		in->lpVtbl->UnlockVertexBuffer(in);
	}
	if (SUCCEEDED(result))
		result = in->lpVtbl->GetDevice(in, &device);
	if (SUCCEEDED(result)) {
		const DWORD options = (in->lpVtbl->GetOptions(in) & ~D3DXMESH_32BIT) | (own.count > 0xffff ? D3DXMESH_32BIT : 0);
		result = D3DXCreateMesh(faces * cut, own.count, options, elements, device, &made);
		IDirect3DDevice9_Release(device);
	}
	void *to;
	if (SUCCEEDED(result) && SUCCEEDED(result = made->lpVtbl->LockVertexBuffer(made, 0, &to))) {
		memcpy(to, own.to, (size_t)own.count * own.size);
		made->lpVtbl->UnlockVertexBuffer(made);
		result = write_indices((ID3DXBaseMesh *)made, indices);
	}
	if (SUCCEEDED(result) && SUCCEEDED(result = in->lpVtbl->LockAttributeBuffer(in, D3DLOCK_READONLY, &from))) {
		if (SUCCEEDED(result = made->lpVtbl->LockAttributeBuffer(made, 0, &attributes))) {
			for (DWORD face = 0; face < faces * cut; ++face)
				attributes[face] = from[face / cut];
			made->lpVtbl->UnlockAttributeBuffer(made);
		}
		in->lpVtbl->UnlockAttributeBuffer(in);
	}
	if (SUCCEEDED(result) && adjacency_out && SUCCEEDED(result = D3DXCreateBuffer(faces * cut * 3 * sizeof(DWORD), &joined)))
		result = join_faces(indices, faces * cut, own.count, own.points, ID3DXBuffer_GetBufferPointer(joined));
	FREE(corners);
	FREE(rows);
	FREE(indices);
	FREE(own.points);
	FREE(own.to);
	if (FAILED(result)) {
		if (made)
			made->lpVtbl->Release(made);
		if (joined)
			ID3DXBuffer_Release(joined);
		return result;
	}
	*out = made;
	if (adjacency_out)
		*adjacency_out = joined;
	return D3D_OK;
}
