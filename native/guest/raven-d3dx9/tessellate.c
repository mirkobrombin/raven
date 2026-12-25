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
