/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Meshes of simple solids, each vertex with its position and normal. */
#include "mesh.h"

BOOL start_shape(shape *own, IDirect3DDevice9 *device, UINT faces, UINT vertices)
{
	memset(own, 0, sizeof *own);
	own->result = D3DXCreateMeshFVF(faces, vertices, D3DXMESH_MANAGED, D3DFVF_XYZ | D3DFVF_NORMAL, device, &own->mesh);
	if (SUCCEEDED(own->result) && FAILED(own->result = own->mesh->lpVtbl->LockVertexBuffer(own->mesh, 0, (void **)&own->vertices)))
		own->vertices = NULL;
	if (SUCCEEDED(own->result) && FAILED(own->result = own->mesh->lpVtbl->LockIndexBuffer(own->mesh, 0, (void **)&own->faces)))
		own->faces = NULL;
	return SUCCEEDED(own->result);
}

/* All the faces are of subset 0, which the mesh says of itself; `adjacency` is by the positions. */
HRESULT end_shape(shape *own, ID3DXMesh **out, ID3DXBuffer **adjacency)
{
	const D3DXATTRIBUTERANGE whole = {0, 0, own->mesh ? own->mesh->lpVtbl->GetNumFaces(own->mesh) : 0, 0, own->mesh ? own->mesh->lpVtbl->GetNumVertices(own->mesh) : 0};
	if (own->vertices)
		own->mesh->lpVtbl->UnlockVertexBuffer(own->mesh);
	if (own->faces)
		own->mesh->lpVtbl->UnlockIndexBuffer(own->mesh);
	if (SUCCEEDED(own->result))
		own->result = own->mesh->lpVtbl->SetAttributeTable(own->mesh, &whole, 1);
	if (SUCCEEDED(own->result) && adjacency && SUCCEEDED(own->result = D3DXCreateBuffer(whole.FaceCount * 3 * sizeof(DWORD), adjacency))) {
		own->result = own->mesh->lpVtbl->GenerateAdjacency(own->mesh, 0.00001f, ID3DXBuffer_GetBufferPointer(*adjacency));
		if (FAILED(own->result)) {
			ID3DXBuffer_Release(*adjacency);
			*adjacency = NULL;
		}
	}
	if (SUCCEEDED(own->result))
		*out = own->mesh;
	else if (own->mesh)
		own->mesh->lpVtbl->Release(own->mesh);
	return own->result;
}

void put_face(WORD **at, UINT a, UINT b, UINT c)
{
	(*at)[0] = (WORD)a;
	(*at)[1] = (WORD)b;
	(*at)[2] = (WORD)c;
	*at += 3;
}

HRESULT WINAPI D3DXCreateBox(IDirect3DDevice9 *device, float width, float height, float depth, ID3DXMesh **out, ID3DXBuffer **adjacency)
{
	/* Each side by its normal and the two ways along it, that make corners in the order of the clock seen from outside. */
	static const signed char sides[6][3][3] = {{{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}}, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
		{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}, {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}}, {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}};
	const float half[3] = {width / 2, height / 2, depth / 2};
	shape own;
	if (!device || !out || width < 0 || height < 0 || depth < 0)
		return D3DERR_INVALIDCALL;
	if (start_shape(&own, device, 12, 24)) {
		WORD *face = own.faces;
		for (UINT side = 0; side < 6; ++side) {
			for (UINT corner = 0; corner < 4; ++corner) {
				shape_vertex *const vertex = &own.vertices[side * 4 + corner];
				const int first = corner == 1 || corner == 2 ? 1 : -1, second = corner >= 2 ? 1 : -1;
				for (UINT axis = 0; axis < 3; ++axis) {
					(&vertex->normal.x)[axis] = sides[side][0][axis];
					(&vertex->place.x)[axis] = (float)(sides[side][0][axis] + first * sides[side][1][axis] + second * sides[side][2][axis]) * half[axis];
				}
			}
			put_face(&face, side * 4, side * 4 + 1, side * 4 + 2);
			put_face(&face, side * 4 + 2, side * 4 + 3, side * 4);
		}
	}
	return end_shape(&own, out, adjacency);
}
