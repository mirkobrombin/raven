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
