/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Meshes: vertices, triangles and the subset each triangle belongs to. */
#include "mesh.h"

typedef struct {
	ID3DXMesh ID3DXMesh_iface;
	LONG references;
	IDirect3DDevice9 *device;
	DWORD faces, vertices, options, fvf;
	UINT vertex_size;
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	IDirect3DVertexDeclaration9 *vertex_declaration;
	IDirect3DVertexBuffer9 *vertex_buffer;
	IDirect3DIndexBuffer9 *index_buffer;
	DWORD *attributes;
	LONG attribute_locks;
	D3DXATTRIBUTERANGE *table;
	DWORD table_size;
} mesh;

#define SELF(iface) ((mesh *)(iface))
#define INDEX_SIZE(options) ((options) & D3DXMESH_32BIT ? 4u : 2u)

/* ---- numbers ---- */

DWORD *read_indices(ID3DXBaseMesh *of)
{
	const DWORD count = of->lpVtbl->GetNumFaces(of) * 3;
	DWORD *const out = ALLOC(MAX(count, 1) * sizeof *out);
	void *data;
	if (!out || FAILED(of->lpVtbl->LockIndexBuffer(of, D3DLOCK_READONLY, &data))) {
		FREE(out);
		return NULL;
	}
	if (of->lpVtbl->GetOptions(of) & D3DXMESH_32BIT)
		memcpy(out, data, count * sizeof *out);
	else
		for (DWORD index = 0; index < count; ++index)
			out[index] = ((const WORD *)data)[index];
	of->lpVtbl->UnlockIndexBuffer(of);
	return out;
}

HRESULT write_indices(ID3DXBaseMesh *of, const DWORD *indices)
{
	const DWORD count = of->lpVtbl->GetNumFaces(of) * 3;
	void *data;
	const HRESULT result = of->lpVtbl->LockIndexBuffer(of, 0, &data);
	if (FAILED(result))
		return result;
	if (of->lpVtbl->GetOptions(of) & D3DXMESH_32BIT)
		memcpy(data, indices, count * sizeof *indices);
	else
		for (DWORD index = 0; index < count; ++index)
			((WORD *)data)[index] = (WORD)indices[index];
	return of->lpVtbl->UnlockIndexBuffer(of);
}

D3DXVECTOR3 *read_positions(ID3DXBaseMesh *of)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	const DWORD count = of->lpVtbl->GetNumVertices(of), size = of->lpVtbl->GetNumBytesPerVertex(of);
	BYTE *data;
	if (FAILED(of->lpVtbl->GetDeclaration(of, declaration)))
		return NULL;
	const D3DVERTEXELEMENT9 *own = find_element(declaration, D3DDECLUSAGE_POSITION, 0);
	if (!own)
		own = find_element(declaration, D3DDECLUSAGE_POSITIONT, 0);
	D3DXVECTOR3 *const out = own ? ALLOC(MAX(count, 1) * sizeof *out) : NULL;
	if (!out || FAILED(of->lpVtbl->LockVertexBuffer(of, D3DLOCK_READONLY, (void **)&data))) {
		FREE(out);
		return NULL;
	}
	for (DWORD index = 0; index < count; ++index) {
		D3DXVECTOR4 value;
		read_element(data + index * size + own->Offset, own->Type, &value);
		out[index] = (D3DXVECTOR3){value.x, value.y, value.z};
	}
	of->lpVtbl->UnlockVertexBuffer(of);
	return out;
}

/* ---- the object ---- */
