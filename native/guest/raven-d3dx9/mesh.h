/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts that work on meshes share. */
#pragma once

#include "d3dx.h"

#define NOWHERE 0xffffffffu

/* One value of a vertex, as numbers: what a declaration's type leaves out is 0, 0, 0, 1. */
UINT element_size(BYTE type);
void read_element(const void *from, BYTE type, D3DXVECTOR4 *out);
void write_element(void *to, BYTE type, const D3DXVECTOR4 *value);
const D3DVERTEXELEMENT9 *find_element(const D3DVERTEXELEMENT9 *list, BYTE usage, BYTE index);

/* The indices of a mesh, three for each face, in a block of their own. */
DWORD *read_indices(ID3DXBaseMesh *mesh);
HRESULT write_indices(ID3DXBaseMesh *mesh, const DWORD *indices);
/* The positions of a mesh, one after the other. */
D3DXVECTOR3 *read_positions(ID3DXBaseMesh *mesh);

/* Which face lies across each edge of each, for faces whose corners are named by `points` instead of their own numbers when it is given. */
HRESULT join_faces(const DWORD *indices, UINT faces, UINT vertices, const DWORD *points, DWORD *adjacency);
/* An order of the faces that uses the vertices again while a small cache still has them: order[new] = old. */
HRESULT order_faces(const DWORD *indices, UINT faces, UINT vertices, DWORD *order);

/* A mesh of positions and normals that is being made, open for writing. */
typedef struct {
	D3DXVECTOR3 place, normal;
} shape_vertex;

typedef struct {
	ID3DXMesh *mesh;
	shape_vertex *vertices;
	WORD *faces;
	HRESULT result;
} shape;

BOOL start_shape(shape *own, IDirect3DDevice9 *device, UINT faces, UINT vertices);
HRESULT end_shape(shape *own, ID3DXMesh **out, ID3DXBuffer **adjacency);
void put_face(WORD **at, UINT a, UINT b, UINT c);
