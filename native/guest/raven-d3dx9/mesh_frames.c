/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Normals of a mesh, and the directions its texture runs in at each vertex. */
#include "mesh.h"

typedef struct {
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	DWORD faces, vertices, size, *indices, *points;
	D3DXVECTOR3 *places;
	D3DXVECTOR3 *normals, *along_u, *along_v;
} frame_work;

static void end_work(frame_work *own)
{
	FREE(own->indices);
	FREE(own->points);
	FREE(own->places);
	FREE(own->normals);
	FREE(own->along_u);
	FREE(own->along_v);
}

static HRESULT start_work(ID3DXBaseMesh *of, const DWORD *adjacency, frame_work *own)
{
	memset(own, 0, sizeof *own);
	const HRESULT result = of->lpVtbl->GetDeclaration(of, own->declaration);
	if (FAILED(result))
		return result;
	own->faces = of->lpVtbl->GetNumFaces(of);
	own->vertices = of->lpVtbl->GetNumVertices(of);
	own->size = of->lpVtbl->GetNumBytesPerVertex(of);
	own->indices = read_indices(of);
	own->places = read_positions(of);
	own->points = ALLOC(own->vertices * sizeof *own->points);
	own->normals = ALLOC(own->vertices * sizeof *own->normals);
	own->along_u = ALLOC(own->vertices * sizeof *own->along_u);
	own->along_v = ALLOC(own->vertices * sizeof *own->along_v);
	if (!own->indices || !own->places || !own->points || !own->normals || !own->along_u || !own->along_v)
		return E_OUTOFMEMORY;
	/* The faces around a point count for all the vertices that lie there, when the mesh says which do. */
	if (adjacency)
		return of->lpVtbl->ConvertAdjacencyToPointReps(of, adjacency, own->points);
	for (DWORD index = 0; index < own->vertices; ++index)
		own->points[index] = index;
	return D3D_OK;
}

static HRESULT read_values(ID3DXBaseMesh *of, const frame_work *own, DWORD usage, DWORD index, D3DXVECTOR4 **out)
{
	const D3DVERTEXELEMENT9 *const from = find_element(own->declaration, (BYTE)usage, (BYTE)index);
	BYTE *data;
	if (!from)
		return D3DERR_INVALIDCALL;
	*out = ALLOC(own->vertices * sizeof **out);
	if (!*out)
		return E_OUTOFMEMORY;
	const HRESULT result = of->lpVtbl->LockVertexBuffer(of, D3DLOCK_READONLY, (void **)&data);
	if (FAILED(result))
		return result;
	for (DWORD vertex = 0; vertex < own->vertices; ++vertex)
		read_element(data + (size_t)vertex * own->size + from->Offset, from->Type, &(*out)[vertex]);
	return of->lpVtbl->UnlockVertexBuffer(of);
}

static HRESULT write_values(ID3DXBaseMesh *of, const frame_work *own, DWORD usage, DWORD index, const D3DXVECTOR3 *values)
{
	const D3DVERTEXELEMENT9 *const to = find_element(own->declaration, (BYTE)usage, (BYTE)index);
	BYTE *data;
	if (!to)
		return D3DERR_INVALIDCALL;
	const HRESULT result = of->lpVtbl->LockVertexBuffer(of, 0, (void **)&data);
	if (FAILED(result))
		return result;
	for (DWORD vertex = 0; vertex < own->vertices; ++vertex) {
		const D3DXVECTOR3 *const from = &values[own->points[vertex]];
		const D3DXVECTOR4 value = {from->x, from->y, from->z, 1};
		write_element(data + (size_t)vertex * own->size + to->Offset, to->Type, &value);
	}
	return of->lpVtbl->UnlockVertexBuffer(of);
}

/* What a face counts for at one of its corners. */
static float corner_weight(const D3DXVECTOR3 *const places[3], UINT corner, float area, DWORD flags)
{
	D3DXVECTOR3 first, second;
	if (flags & D3DXTANGENT_WEIGHT_EQUAL)
		return 1;
	if (flags & D3DXTANGENT_WEIGHT_BY_AREA)
		return area;
	D3DXVec3Subtract(&first, places[(corner + 1) % 3], places[corner]);
	D3DXVec3Subtract(&second, places[(corner + 2) % 3], places[corner]);
	D3DXVec3Normalize(&first, &first);
	D3DXVec3Normalize(&second, &second);
	return (float)acos(MIN(MAX(D3DXVec3Dot(&first, &second), -1.0f), 1.0f));
}

static void add_scaled(D3DXVECTOR3 *to, const D3DXVECTOR3 *value, float scale)
{
	to->x += value->x * scale;
	to->y += value->y * scale;
	to->z += value->z * scale;
}

static void sum_normals(frame_work *own, DWORD flags)
{
	for (DWORD face = 0; face < own->faces; ++face) {
		const DWORD *const corners = &own->indices[face * 3];
		const D3DXVECTOR3 *const places[3] = {&own->places[corners[0]], &own->places[corners[1]], &own->places[corners[2]]};
		D3DXVECTOR3 first, second, normal;
		D3DXVec3Subtract(&first, places[1], places[0]);
		D3DXVec3Subtract(&second, places[2], places[0]);
		if (flags & D3DXTANGENT_WIND_CW)
			D3DXVec3Cross(&normal, &second, &first);
		else
			D3DXVec3Cross(&normal, &first, &second);
		const float area = D3DXVec3Length(&normal);
		D3DXVec3Normalize(&normal, &normal);
		for (UINT corner = 0; corner < 3; ++corner)
			add_scaled(&own->normals[own->points[corners[corner]]], &normal, corner_weight(places, corner, area, flags));
	}
	for (DWORD vertex = 0; vertex < own->vertices; ++vertex)
		if (own->points[vertex] == vertex)
			D3DXVec3Normalize(&own->normals[vertex], &own->normals[vertex]);
}

/* The shorter way between two places of a texture that repeats. */
static float step(float from, float to, BOOL wraps)
{
	const float way = to - from;
	return wraps ? way - (float)floor(way + 0.5) : way;
}

static void sum_directions(frame_work *own, const D3DXVECTOR4 *texture, DWORD flags)
{
	for (DWORD face = 0; face < own->faces; ++face) {
		const DWORD *const corners = &own->indices[face * 3];
		const D3DXVECTOR3 *const places[3] = {&own->places[corners[0]], &own->places[corners[1]], &own->places[corners[2]]};
		const D3DXVECTOR4 *const at = &texture[corners[0]];
		const BOOL wraps_u = (flags & D3DXTANGENT_WRAP_U) != 0, wraps_v = (flags & D3DXTANGENT_WRAP_V) != 0;
		const float u1 = step(at->x, texture[corners[1]].x, wraps_u), u2 = step(at->x, texture[corners[2]].x, wraps_u);
		const float v1 = step(at->y, texture[corners[1]].y, wraps_v), v2 = step(at->y, texture[corners[2]].y, wraps_v);
		const float size = u1 * v2 - u2 * v1;
		D3DXVECTOR3 first, second, u = {0, 0, 0}, v = {0, 0, 0}, across;
		if (!size)
			continue;
		D3DXVec3Subtract(&first, places[1], places[0]);
		D3DXVec3Subtract(&second, places[2], places[0]);
		add_scaled(&u, &first, v2 / size);
		add_scaled(&u, &second, -v1 / size);
		add_scaled(&v, &second, u1 / size);
		add_scaled(&v, &first, -u2 / size);
		if (!(flags & D3DXTANGENT_DONT_NORMALIZE_PARTIALS)) {
			D3DXVec3Normalize(&u, &u);
			D3DXVec3Normalize(&v, &v);
		}
		const float area = D3DXVec3Length(D3DXVec3Cross(&across, &first, &second));
		for (UINT corner = 0; corner < 3; ++corner) {
			const float weight = corner_weight(places, corner, area, flags);
			add_scaled(&own->along_u[own->points[corners[corner]]], &u, weight);
			add_scaled(&own->along_v[own->points[corners[corner]]], &v, weight);
		}
	}
}

/* The directions lie across the normal; one of them may follow from the other two. */
static void settle_directions(frame_work *own, DWORD flags)
{
	const BOOL scales = !(flags & D3DXTANGENT_DONT_NORMALIZE_PARTIALS);
	for (DWORD vertex = 0; vertex < own->vertices; ++vertex) {
		D3DXVECTOR3 *const u = &own->along_u[vertex], *const v = &own->along_v[vertex];
		const D3DXVECTOR3 *const normal = &own->normals[vertex];
		D3DXVECTOR3 turned;
		if (own->points[vertex] != vertex)
			continue;
		if (!(flags & D3DXTANGENT_DONT_ORTHOGONALIZE)) {
			const float side = D3DXVec3Dot(D3DXVec3Cross(&turned, normal, u), v) < 0 ? -1.0f : 1.0f;
			add_scaled(u, normal, -D3DXVec3Dot(u, normal));
			add_scaled(v, normal, -D3DXVec3Dot(v, normal));
			if (flags & D3DXTANGENT_ORTHOGONALIZE_FROM_V)
				D3DXVec3Scale(u, D3DXVec3Cross(&turned, v, normal), side);
			else if (flags & D3DXTANGENT_ORTHOGONALIZE_FROM_U)
				D3DXVec3Scale(v, D3DXVec3Cross(&turned, normal, u), side);
		}
		if (scales) {
			D3DXVec3Normalize(u, u);
			D3DXVec3Normalize(v, v);
		}
	}
}
