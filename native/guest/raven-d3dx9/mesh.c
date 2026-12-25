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

static void mesh_free(mesh *self)
{
	if (self->vertex_buffer)
		IDirect3DVertexBuffer9_Release(self->vertex_buffer);
	if (self->index_buffer)
		IDirect3DIndexBuffer9_Release(self->index_buffer);
	if (self->vertex_declaration)
		IDirect3DVertexDeclaration9_Release(self->vertex_declaration);
	if (self->device)
		IDirect3DDevice9_Release(self->device);
	FREE(self->attributes);
	FREE(self->table);
	FREE(self);
}

static ULONG WINAPI mesh_add(ID3DXMesh *iface)
{
	return InterlockedIncrement(&SELF(iface)->references);
}

static HRESULT WINAPI mesh_query(ID3DXMesh *iface, REFIID riid, void **out)
{
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ID3DXBaseMesh) || IsEqualIID(riid, &IID_ID3DXMesh) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	mesh_add(iface);
	return S_OK;
}

static ULONG WINAPI mesh_release(ID3DXMesh *iface)
{
	const ULONG left = InterlockedDecrement(&SELF(iface)->references);
	if (!left)
		mesh_free(SELF(iface));
	return left;
}

static HRESULT draw_faces(const mesh *self, DWORD first, DWORD count, DWORD first_vertex, DWORD vertices)
{
	return IDirect3DDevice9_DrawIndexedPrimitive(self->device, D3DPT_TRIANGLELIST, 0, first_vertex, vertices, first * 3, count);
}

static HRESULT WINAPI mesh_draw(ID3DXMesh *iface, DWORD attribute)
{
	const mesh *const self = SELF(iface);
	HRESULT result = self->fvf ? IDirect3DDevice9_SetFVF(self->device, self->fvf) : IDirect3DDevice9_SetVertexDeclaration(self->device, self->vertex_declaration);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_SetStreamSource(self->device, 0, self->vertex_buffer, 0, self->vertex_size);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_SetIndices(self->device, self->index_buffer);
	if (self->table_size) {
		for (DWORD index = 0; SUCCEEDED(result) && index < self->table_size; ++index)
			if (self->table[index].AttribId == attribute && self->table[index].FaceCount)
				result = draw_faces(self, self->table[index].FaceStart, self->table[index].FaceCount, self->table[index].VertexStart, self->table[index].VertexCount);
		return result;
	}
	/* Without a table the faces of a subset may lie anywhere. */
	for (DWORD face = 0; SUCCEEDED(result) && face < self->faces;) {
		const DWORD first = face;
		if (self->attributes[face] != attribute) {
			++face;
			continue;
		}
		while (face < self->faces && self->attributes[face] == attribute)
			++face;
		result = draw_faces(self, first, face - first, 0, self->vertices);
	}
	return result;
}

static DWORD WINAPI mesh_faces(ID3DXMesh *iface)
{
	return SELF(iface)->faces;
}

static DWORD WINAPI mesh_vertices(ID3DXMesh *iface)
{
	return SELF(iface)->vertices;
}

static DWORD WINAPI mesh_fvf(ID3DXMesh *iface)
{
	return SELF(iface)->fvf;
}

static HRESULT WINAPI mesh_declaration(ID3DXMesh *iface, D3DVERTEXELEMENT9 out[MAX_FVF_DECL_SIZE])
{
	const mesh *const self = SELF(iface);
	if (!out)
		return D3DERR_INVALIDCALL;
	memcpy(out, self->declaration, (D3DXGetDeclLength(self->declaration) + 1) * sizeof *out);
	return D3D_OK;
}

static DWORD WINAPI mesh_vertex_size(ID3DXMesh *iface)
{
	return SELF(iface)->vertex_size;
}

static DWORD WINAPI mesh_options(ID3DXMesh *iface)
{
	return SELF(iface)->options;
}

static HRESULT WINAPI mesh_device(ID3DXMesh *iface, IDirect3DDevice9 **out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = SELF(iface)->device;
	IDirect3DDevice9_AddRef(*out);
	return D3D_OK;
}

static HRESULT WINAPI mesh_vertex_buffer(ID3DXMesh *iface, IDirect3DVertexBuffer9 **out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = SELF(iface)->vertex_buffer;
	IDirect3DVertexBuffer9_AddRef(*out);
	return D3D_OK;
}

static HRESULT WINAPI mesh_index_buffer(ID3DXMesh *iface, IDirect3DIndexBuffer9 **out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = SELF(iface)->index_buffer;
	IDirect3DIndexBuffer9_AddRef(*out);
	return D3D_OK;
}

static HRESULT WINAPI mesh_lock_vertices(ID3DXMesh *iface, DWORD flags, void **data)
{
	return IDirect3DVertexBuffer9_Lock(SELF(iface)->vertex_buffer, 0, 0, data, flags);
}

static HRESULT WINAPI mesh_unlock_vertices(ID3DXMesh *iface)
{
	return IDirect3DVertexBuffer9_Unlock(SELF(iface)->vertex_buffer);
}

static HRESULT WINAPI mesh_lock_indices(ID3DXMesh *iface, DWORD flags, void **data)
{
	return IDirect3DIndexBuffer9_Lock(SELF(iface)->index_buffer, 0, 0, data, flags);
}

static HRESULT WINAPI mesh_unlock_indices(ID3DXMesh *iface)
{
	return IDirect3DIndexBuffer9_Unlock(SELF(iface)->index_buffer);
}

static HRESULT WINAPI mesh_table(ID3DXMesh *iface, D3DXATTRIBUTERANGE *out, DWORD *size)
{
	const mesh *const self = SELF(iface);
	if (!size)
		return D3DERR_INVALIDCALL;
	if (out)
		memcpy(out, self->table, MIN(*size, self->table_size) * sizeof *out);
	*size = self->table_size;
	return D3D_OK;
}

static HRESULT WINAPI mesh_set_table(ID3DXMesh *iface, const D3DXATTRIBUTERANGE *table, DWORD size)
{
	mesh *const self = SELF(iface);
	if (size && !table)
		return D3DERR_INVALIDCALL;
	D3DXATTRIBUTERANGE *const own = size ? ALLOC(size * sizeof *own) : NULL;
	if (size && !own)
		return E_OUTOFMEMORY;
	if (size)
		memcpy(own, table, size * sizeof *own);
	FREE(self->table);
	self->table = own;
	self->table_size = size;
	return D3D_OK;
}

/* Changing what subset a face is of makes the table untrue. */
static HRESULT WINAPI mesh_lock_attributes(ID3DXMesh *iface, DWORD flags, DWORD **data)
{
	mesh *const self = SELF(iface);
	if (!data)
		return D3DERR_INVALIDCALL;
	InterlockedIncrement(&self->attribute_locks);
	if (!(flags & D3DLOCK_READONLY))
		mesh_set_table(iface, NULL, 0);
	*data = self->attributes;
	return D3D_OK;
}

static HRESULT WINAPI mesh_unlock_attributes(ID3DXMesh *iface)
{
	mesh *const self = SELF(iface);
	if (InterlockedDecrement(&self->attribute_locks) >= 0)
		return D3D_OK;
	InterlockedIncrement(&self->attribute_locks);
	return D3DERR_INVALIDCALL;
}

/* ---- adjacency ---- */

HRESULT join_faces(const DWORD *indices, UINT faces, UINT vertices, const DWORD *points, DWORD *adjacency)
{
	/* The edges that start at a point form a list; an edge joins the first free one that runs the other way. */
	DWORD *const first = ALLOC(MAX(vertices, 1) * sizeof *first), *const next = ALLOC(MAX(faces, 1) * 3 * sizeof *next);
	if (!first || !next) {
		FREE(first);
		FREE(next);
		return E_OUTOFMEMORY;
	}
	memset(first, 0xff, vertices * sizeof *first);
	memset(adjacency, 0xff, (size_t)faces * 3 * sizeof *adjacency);
#define POINT_OF(face, corner) (points ? points[indices[(face) * 3 + (corner) % 3]] : indices[(face) * 3 + (corner) % 3])
	for (UINT face = faces; face--;)
		for (UINT corner = 3; corner--;) {
			const DWORD from = POINT_OF(face, corner);
			next[face * 3 + corner] = first[from];
			first[from] = face * 3 + corner;
		}
	for (UINT face = 0; face < faces; ++face) {
		const DWORD a = POINT_OF(face, 0), b = POINT_OF(face, 1), c = POINT_OF(face, 2);
		if (a == b || b == c || c == a)
			continue;
		for (UINT corner = 0; corner < 3; ++corner) {
			const DWORD from = POINT_OF(face, corner), to = POINT_OF(face, corner + 1);
			if (adjacency[face * 3 + corner] != NOWHERE)
				continue;
			for (DWORD edge = first[to]; edge != NOWHERE; edge = next[edge]) {
				const UINT other = edge / 3, own = edge % 3;
				if (other == face || adjacency[edge] != NOWHERE || POINT_OF(other, own + 1) != from || POINT_OF(other, own + 2) == from ||
					POINT_OF(other, own + 2) == to)
					continue;
				adjacency[edge] = face;
				adjacency[face * 3 + corner] = other;
				break;
			}
		}
	}
#undef POINT_OF
	FREE(first);
	FREE(next);
	return D3D_OK;
}

static HRESULT WINAPI mesh_points_to_adjacency(ID3DXMesh *iface, const DWORD *points, DWORD *adjacency)
{
	const mesh *const self = SELF(iface);
	if (!adjacency)
		return D3DERR_INVALIDCALL;
	DWORD *const indices = read_indices((ID3DXBaseMesh *)iface);
	const HRESULT result = indices ? join_faces(indices, self->faces, self->vertices, points, adjacency) : E_OUTOFMEMORY;
	FREE(indices);
	return result;
}

static DWORD lowest(DWORD *points, DWORD at)
{
	while (points[at] != at)
		at = points[at] = points[points[at]];
	return at;
}
