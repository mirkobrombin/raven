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
