/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Joining vertices that are the same, parting those that hold two surfaces together, and joining and cutting whole meshes. */
#include "mesh.h"

static HRESULT device_of(ID3DXMesh *mesh, IDirect3DDevice9 **out)
{
	return mesh->lpVtbl->GetDevice(mesh, out);
}

/* ---- vertices that hold surfaces together by a point ---- */

/* The corners that need a vertex of their own: `split` has for each corner the vertex it is to use, new ones counted from the mesh's own on.
 * Faces around a vertex that no chain of neighbours joins are two surfaces that meet in a point; two faces of the same three vertices are the
 * sides of one sheet. `why` becomes the first vertex found. */
static HRESULT find_splits(ID3DXMesh *mesh, const DWORD *adjacency, DWORD kinds, DWORD **out, DWORD **origins, DWORD *count, DWORD *why)
{
	ID3DXBaseMesh *const base = (ID3DXBaseMesh *)mesh;
	const DWORD faces = mesh->lpVtbl->GetNumFaces(mesh), vertices = mesh->lpVtbl->GetNumVertices(mesh);
	DWORD *const indices = read_indices(base), *const split = ALLOC(faces * 3 * sizeof *split), *const from = ALLOC(faces * 3 * sizeof *from);
	DWORD *const owner = ALLOC(vertices * sizeof *owner);
	BYTE *const seen = ALLOC(faces * 3);
	HRESULT result = indices && split && from && owner && seen ? D3D_OK : E_OUTOFMEMORY;
	*count = 0;
	*why = NOWHERE;
	for (DWORD index = 0; SUCCEEDED(result) && index < vertices; ++index)
		owner[index] = NOWHERE;
	for (DWORD corner = 0; SUCCEEDED(result) && corner < faces * 3; ++corner) {
		if (seen[corner])
			continue;
		const DWORD vertex = indices[corner];
		DWORD own = vertex;
		if (owner[vertex] != NOWHERE && kinds & D3DXCLEAN_BOWTIES) {
			own = vertices + *count;
			from[(*count)++] = vertex;
			*why = *why == NOWHERE ? vertex : *why;
		}
		owner[vertex] = corner / 3;
		/* Around the vertex, both ways from here, as far as neighbours go. */
		for (UINT way = 0; way < 2; ++way) {
			DWORD face = corner / 3;
			UINT at = corner % 3;
			for (DWORD turns = 0; turns < faces; ++turns) {
				seen[face * 3 + at] = 1;
				split[face * 3 + at] = own;
				const DWORD next = adjacency[face * 3 + (way ? (at + 2) % 3 : at)];
				if (next >= faces)
					break;
				UINT place = 0;
				while (place < 3 && indices[next * 3 + place] != vertex)
					++place;
				if (place == 3 || seen[next * 3 + place])
					break;
				face = next;
				at = place;
			}
		}
	}
	for (DWORD face = 0; SUCCEEDED(result) && kinds & D3DXCLEAN_BACKFACING && face < faces; ++face)
		for (UINT edge = 0; edge < 3; ++edge) {
			const DWORD other = adjacency[face * 3 + edge];
			UINT same = 0;
			if (other >= faces || other <= face)
				continue;
			for (UINT a = 0; a < 3; ++a)
				for (UINT b = 0; b < 3; ++b)
					same += indices[face * 3 + a] == indices[other * 3 + b];
			if (same != 3 || *count + 3 > faces * 3)
				continue;
			*why = *why == NOWHERE ? indices[face * 3] : *why;
			for (UINT corner = 0; corner < 3; ++corner) {
				split[other * 3 + corner] = vertices + *count;
				from[(*count)++] = indices[other * 3 + corner];
			}
			break;
		}
	FREE(indices);
	FREE(owner);
	FREE(seen);
	if (FAILED(result)) {
		FREE(split);
		FREE(from);
		return result;
	}
	*out = split;
	*origins = from;
	return D3D_OK;
}

HRESULT WINAPI D3DXCleanMesh(D3DXCLEANTYPE kinds, ID3DXMesh *in, const DWORD *adjacency_in, ID3DXMesh **out, DWORD *adjacency_out, ID3DXBuffer **errors)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	DWORD *split, *from, count, why, *attributes, *copies;
	IDirect3DDevice9 *device;
	BYTE *old, *new;
	if (errors)
		*errors = NULL;
	if (!in || !adjacency_in || !out || !adjacency_out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	HRESULT result = find_splits(in, adjacency_in, kinds, &split, &from, &count, &why);
	if (FAILED(result))
		return result;
	const DWORD faces = in->lpVtbl->GetNumFaces(in), vertices = in->lpVtbl->GetNumVertices(in), size = in->lpVtbl->GetNumBytesPerVertex(in);
	if (!count) {
		in->lpVtbl->AddRef(in);
		*out = in;
		memmove(adjacency_out, adjacency_in, faces * 3 * sizeof *adjacency_out);
		goto done;
	}
	in->lpVtbl->GetDeclaration(in, declaration);
	const DWORD options = in->lpVtbl->GetOptions(in) | (vertices + count > 0xffff ? D3DXMESH_32BIT : 0);
	result = device_of(in, &device);
	if (FAILED(result))
		goto done;
	result = D3DXCreateMesh(faces, vertices + count, options, declaration, device, out);
	IDirect3DDevice9_Release(device);
	if (FAILED(result))
		goto done;
	result = write_indices((ID3DXBaseMesh *)*out, split);
	if (SUCCEEDED(result) && SUCCEEDED(result = in->lpVtbl->LockVertexBuffer(in, D3DLOCK_READONLY, (void **)&old))) {
		if (SUCCEEDED(result = (*out)->lpVtbl->LockVertexBuffer(*out, 0, (void **)&new))) {
			memcpy(new, old, (size_t)vertices * size);
			for (DWORD index = 0; index < count; ++index)
				memcpy(new + (size_t)(vertices + index) * size, old + (size_t)from[index] * size, size);
			(*out)->lpVtbl->UnlockVertexBuffer(*out);
		}
		in->lpVtbl->UnlockVertexBuffer(in);
	}
	if (SUCCEEDED(result) && SUCCEEDED(result = in->lpVtbl->LockAttributeBuffer(in, D3DLOCK_READONLY, &attributes))) {
		if (SUCCEEDED(result = (*out)->lpVtbl->LockAttributeBuffer(*out, 0, &copies))) {
			memcpy(copies, attributes, faces * sizeof *copies);
			(*out)->lpVtbl->UnlockAttributeBuffer(*out);
		}
		in->lpVtbl->UnlockAttributeBuffer(in);
	}
	/* Faces that no longer share the vertices of an edge are no neighbours. */
	for (DWORD edge = 0; SUCCEEDED(result) && edge < faces * 3; ++edge) {
		const DWORD other = adjacency_in[edge], a = split[edge], b = split[edge / 3 * 3 + (edge + 1) % 3];
		UINT shared = 0;
		for (UINT corner = 0; other < faces && corner < 3; ++corner)
			shared += split[other * 3 + corner] == a || split[other * 3 + corner] == b;
		adjacency_out[edge] = shared == 2 ? other : NOWHERE;
	}
	if (FAILED(result)) {
		(*out)->lpVtbl->Release(*out);
		*out = NULL;
	}
done:
	FREE(split);
	FREE(from);
	return result;
}

HRESULT WINAPI D3DXValidMesh(ID3DXMesh *mesh, const DWORD *adjacency, ID3DXBuffer **errors)
{
	static const char text[] = "A vertex is shared by fans of faces that are not joined, or by the two sides of one face.";
	DWORD *split, *from, count, why;
	if (errors)
		*errors = NULL;
	if (!mesh || !adjacency)
		return D3DERR_INVALIDCALL;
	const HRESULT result = find_splits(mesh, adjacency, D3DXCLEAN_SIMPLIFICATION, &split, &from, &count, &why);
	if (FAILED(result))
		return result;
	FREE(split);
	FREE(from);
	if (!count)
		return D3D_OK;
	if (errors && SUCCEEDED(D3DXCreateBuffer(sizeof text, errors)))
		memcpy(ID3DXBuffer_GetBufferPointer(*errors), text, sizeof text);
	return D3DXERR_INVALIDMESH;
}

/* ---- vertices that are the same ---- */
