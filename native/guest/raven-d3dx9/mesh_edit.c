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
