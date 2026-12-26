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

static float tolerance(const D3DXWELDEPSILONS *all, const D3DVERTEXELEMENT9 *own)
{
	if (!all)
		return 1e-6f;
	switch (own->Usage) {
	case D3DDECLUSAGE_POSITION:
	case D3DDECLUSAGE_POSITIONT: return all->Position;
	case D3DDECLUSAGE_BLENDWEIGHT:
	case D3DDECLUSAGE_BLENDINDICES: return all->BlendWeights;
	case D3DDECLUSAGE_NORMAL: return all->Normals;
	case D3DDECLUSAGE_PSIZE: return all->PSize;
	case D3DDECLUSAGE_COLOR: return own->UsageIndex ? all->Specular : all->Diffuse;
	case D3DDECLUSAGE_TEXCOORD: return own->UsageIndex < 8 ? all->Texcoords[own->UsageIndex] : 1e-6f;
	case D3DDECLUSAGE_TANGENT: return all->Tangent;
	case D3DDECLUSAGE_BINORMAL: return all->Binormal;
	case D3DDECLUSAGE_TESSFACTOR: return all->TessFactor;
	}
	return 1e-6f;
}

static BOOL near_enough(const BYTE *first, const BYTE *second, const D3DVERTEXELEMENT9 *own, float epsilon)
{
	D3DXVECTOR4 a, b;
	read_element(first + own->Offset, own->Type, &a);
	read_element(second + own->Offset, own->Type, &b);
	return fabs(a.x - b.x) <= epsilon && fabs(a.y - b.y) <= epsilon && fabs(a.z - b.z) <= epsilon && fabs(a.w - b.w) <= epsilon;
}

HRESULT WINAPI D3DXWeldVertices(ID3DXMesh *mesh, DWORD flags, const D3DXWELDEPSILONS *epsilons, const DWORD *adjacency_in, DWORD *adjacency_out,
	DWORD *face_remap, ID3DXBuffer **vertex_remap)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	BYTE *data;
	if (vertex_remap)
		*vertex_remap = NULL;
	if (!mesh)
		return D3DERR_INVALIDCALL;
	ID3DXBaseMesh *const base = (ID3DXBaseMesh *)mesh;
	const DWORD faces = mesh->lpVtbl->GetNumFaces(mesh), vertices = mesh->lpVtbl->GetNumVertices(mesh), size = mesh->lpVtbl->GetNumBytesPerVertex(mesh);
	DWORD *const indices = read_indices(base), *const points = ALLOC(vertices * sizeof *points), *const next = ALLOC(vertices * sizeof *next);
	DWORD *const adjacency = ALLOC(faces * 3 * sizeof *adjacency), *const same = ALLOC(vertices * sizeof *same);
	HRESULT result = indices && points && next && adjacency && same ? mesh->lpVtbl->GetDeclaration(mesh, declaration) : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && adjacency_in)
		memcpy(adjacency, adjacency_in, faces * 3 * sizeof *adjacency);
	else if (SUCCEEDED(result))
		result = mesh->lpVtbl->GenerateAdjacency(mesh, epsilons ? epsilons->Position : 1e-6f, adjacency);
	if (SUCCEEDED(result))
		result = mesh->lpVtbl->ConvertAdjacencyToPointReps(mesh, adjacency, points);
	if (SUCCEEDED(result) && SUCCEEDED(result = mesh->lpVtbl->LockVertexBuffer(mesh, 0, (void **)&data))) {
		/* The vertices of one point are a list that starts at the lowest. */
		memset(next, 0xff, vertices * sizeof *next);
		for (DWORD index = vertices; index--;) {
			same[index] = index;
			if (points[index] != index) {
				next[index] = next[points[index]];
				next[points[index]] = index;
			}
		}
		for (DWORD first = 0; first < vertices; ++first)
			for (DWORD second = points[first] == first ? next[first] : NOWHERE, kept; second != NOWHERE; second = next[second]) {
				/* Against each vertex of the point that stays, the first of which it fits. */
				for (kept = first; kept != second; kept = next[kept]) {
					BOOL whole = TRUE;
					if (same[kept] != kept)
						continue;
					for (const D3DVERTEXELEMENT9 *own = declaration; own->Stream != 0xff; ++own) {
						const BOOL fits = flags & D3DXWELDEPSILONS_WELDALL ||
							near_enough(data + (size_t)kept * size, data + (size_t)second * size, own, tolerance(epsilons, own));
						if (fits && flags & D3DXWELDEPSILONS_WELDPARTIALMATCHES)
							memcpy(data + (size_t)second * size + own->Offset, data + (size_t)kept * size + own->Offset, element_size(own->Type));
						whole &= fits;
					}
					if (whole) {
						same[second] = kept;
						break;
					}
				}
			}
		mesh->lpVtbl->UnlockVertexBuffer(mesh);
		for (DWORD corner = 0; corner < faces * 3; ++corner)
			indices[corner] = same[indices[corner]];
		result = write_indices(base, indices);
	}
	if (SUCCEEDED(result) && flags & D3DXWELDEPSILONS_DONOTREMOVEVERTICES) {
		if (adjacency_out)
			memcpy(adjacency_out, adjacency, faces * 3 * sizeof *adjacency);
		for (DWORD face = 0; face_remap && face < faces; ++face)
			face_remap[face] = face;
		if (vertex_remap && SUCCEEDED(result = D3DXCreateBuffer(vertices * sizeof *same, vertex_remap)))
			memcpy(ID3DXBuffer_GetBufferPointer(*vertex_remap), same, vertices * sizeof *same);
	} else if (SUCCEEDED(result)) {
		result = mesh->lpVtbl->OptimizeInplace(mesh, D3DXMESHOPT_COMPACT, adjacency, adjacency_out, face_remap, vertex_remap);
	}
	FREE(indices);
	FREE(points);
	FREE(next);
	FREE(adjacency);
	FREE(same);
	return result;
}

/* ---- whole meshes ---- */

HRESULT WINAPI D3DXConcatenateMeshes(ID3DXMesh **meshes, UINT count, DWORD options, const D3DXMATRIX *places, const D3DXMATRIX *textures,
	const D3DVERTEXELEMENT9 *declaration, IDirect3DDevice9 *device, ID3DXMesh **out)
{
	D3DVERTEXELEMENT9 own[MAX_FVF_DECL_SIZE];
	DWORD faces = 0, vertices = 0, face_at = 0, vertex_at = 0, attribute_at = 0, *to_attributes = NULL;
	BYTE *to = NULL;
	if (!meshes || !count || !device || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	if (!declaration) {
		meshes[0]->lpVtbl->GetDeclaration(meshes[0], own);
		declaration = own;
	}
	for (UINT index = 0; index < count; ++index) {
		faces += meshes[index]->lpVtbl->GetNumFaces(meshes[index]);
		vertices += meshes[index]->lpVtbl->GetNumVertices(meshes[index]);
	}
	if (vertices > 0xffff)
		options |= D3DXMESH_32BIT;
	HRESULT result = D3DXCreateMesh(faces, vertices, options, declaration, device, out);
	if (FAILED(result))
		return result;
	const DWORD size = (*out)->lpVtbl->GetNumBytesPerVertex(*out);
	DWORD *const indices = ALLOC(faces * 3 * sizeof *indices);
	result = indices ? (*out)->lpVtbl->LockVertexBuffer(*out, 0, (void **)&to) : E_OUTOFMEMORY;
	if (SUCCEEDED(result))
		result = (*out)->lpVtbl->LockAttributeBuffer(*out, 0, &to_attributes);
	for (UINT index = 0; SUCCEEDED(result) && index < count; ++index) {
		/* A copy with the new declaration has the values where they go. */
		ID3DXMesh *copy;
		DWORD *attributes, highest = 0;
		BYTE *from;
		result = meshes[index]->lpVtbl->CloneMesh(meshes[index], D3DXMESH_SYSTEMMEM | D3DXMESH_32BIT, declaration, device, &copy);
		if (FAILED(result))
			break;
		const DWORD own_faces = copy->lpVtbl->GetNumFaces(copy), own_vertices = copy->lpVtbl->GetNumVertices(copy);
		DWORD *const own_indices = read_indices((ID3DXBaseMesh *)copy);
		result = own_indices ? copy->lpVtbl->LockVertexBuffer(copy, D3DLOCK_READONLY, (void **)&from) : E_OUTOFMEMORY;
		if (SUCCEEDED(result)) {
			BYTE *const start = to + (size_t)vertex_at * size;
			memcpy(start, from, (size_t)own_vertices * size);
			copy->lpVtbl->UnlockVertexBuffer(copy);
			for (const D3DVERTEXELEMENT9 *element = declaration; element->Stream != 0xff; ++element) {
				const BOOL place = element->Usage == D3DDECLUSAGE_POSITION, texture = element->Usage == D3DDECLUSAGE_TEXCOORD;
				const BOOL direction = element->Usage == D3DDECLUSAGE_NORMAL || element->Usage == D3DDECLUSAGE_TANGENT || element->Usage == D3DDECLUSAGE_BINORMAL;
				const D3DXMATRIX *const by = texture ? textures : place || direction ? places : NULL;
				for (DWORD vertex = 0; by && vertex < own_vertices; ++vertex) {
					D3DXVECTOR4 value;
					D3DXVECTOR3 three;
					BYTE *const at = start + (size_t)vertex * size + element->Offset;
					read_element(at, element->Type, &value);
					three = (D3DXVECTOR3){value.x, value.y, value.z};
					if (direction)
						D3DXVec3Normalize(&three, D3DXVec3TransformNormal(&three, &three, &by[index]));
					else
						D3DXVec3TransformCoord(&three, &three, &by[index]);
					value = (D3DXVECTOR4){three.x, three.y, three.z, value.w};
					write_element(at, element->Type, &value);
				}
			}
			for (DWORD corner = 0; corner < own_faces * 3; ++corner)
				indices[face_at * 3 + corner] = own_indices[corner] + vertex_at;
			if (SUCCEEDED(result = copy->lpVtbl->LockAttributeBuffer(copy, D3DLOCK_READONLY, &attributes))) {
				for (DWORD face = 0; face < own_faces; ++face) {
					highest = MAX(highest, attributes[face]);
					to_attributes[face_at + face] = attributes[face] + attribute_at;
				}
				copy->lpVtbl->UnlockAttributeBuffer(copy);
			}
			face_at += own_faces;
			vertex_at += own_vertices;
			attribute_at += highest + 1;
		}
		FREE(own_indices);
		copy->lpVtbl->Release(copy);
	}
	if (to)
		(*out)->lpVtbl->UnlockVertexBuffer(*out);
	if (to_attributes)
		(*out)->lpVtbl->UnlockAttributeBuffer(*out);
	if (SUCCEEDED(result))
		result = write_indices((ID3DXBaseMesh *)*out, indices);
	FREE(indices);
	if (FAILED(result)) {
		(*out)->lpVtbl->Release(*out);
		*out = NULL;
	}
	return result;
}

/* Pieces whose faces and vertices are few enough, cut along the order of the faces. */
HRESULT WINAPI D3DXSplitMesh(ID3DXMesh *in, const DWORD *adjacency_in, const DWORD most, const DWORD options, DWORD *count, ID3DXBuffer **out,
	ID3DXBuffer **adjacency_out, ID3DXBuffer **face_out, ID3DXBuffer **vertex_out)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	IDirect3DDevice9 *device = NULL;
	ID3DXMesh **list = NULL;
	DWORD pieces = 0, vertex_total = 0, *attributes = NULL;
	BYTE *from = NULL;
	if (!in || !adjacency_in || most < 3 || !count || !out)
		return D3DERR_INVALIDCALL;
	*count = 0;
	*out = NULL;
	const DWORD faces = in->lpVtbl->GetNumFaces(in), vertices = in->lpVtbl->GetNumVertices(in), size = in->lpVtbl->GetNumBytesPerVertex(in);
	DWORD *const indices = read_indices((ID3DXBaseMesh *)in), *const place = ALLOC(vertices * sizeof *place), *const start = ALLOC((faces + 1) * sizeof *start);
	DWORD *const origins = ALLOC(faces * 3 * sizeof *origins);
	list = ALLOC(faces * sizeof *list);
	HRESULT result = indices && place && start && origins && list ? in->lpVtbl->GetDeclaration(in, declaration) : E_OUTOFMEMORY;
	if (SUCCEEDED(result))
		result = device_of(in, &device);
	if (SUCCEEDED(result))
		result = in->lpVtbl->LockVertexBuffer(in, D3DLOCK_READONLY, (void **)&from);
	if (SUCCEEDED(result))
		result = in->lpVtbl->LockAttributeBuffer(in, D3DLOCK_READONLY, &attributes);
	for (DWORD first = 0, end; SUCCEEDED(result) && first < faces; first = end) {
		DWORD used = 0, *to_attributes;
		BYTE *to;
		memset(place, 0xff, vertices * sizeof *place);
		for (end = first; end < faces && end - first < most; ++end) {
			UINT fresh = 0;
			for (UINT corner = 0; corner < 3; ++corner)
				fresh += place[indices[end * 3 + corner]] == NOWHERE;
			if (used + fresh > most)
				break;
			for (UINT corner = 0; corner < 3; ++corner) {
				DWORD *const own = &place[indices[end * 3 + corner]];
				if (*own == NOWHERE) {
					origins[vertex_total + used] = indices[end * 3 + corner];
					*own = used++;
				}
			}
		}
		result = D3DXCreateMesh(end - first, used, options, declaration, device, &list[pieces]);
		if (FAILED(result))
			break;
		ID3DXMesh *const own = list[pieces];
		start[pieces++] = first;
		for (DWORD corner = first * 3; corner < end * 3; ++corner)
			indices[corner] = place[indices[corner]];
		result = write_indices((ID3DXBaseMesh *)own, &indices[first * 3]);
		if (SUCCEEDED(result) && SUCCEEDED(result = own->lpVtbl->LockVertexBuffer(own, 0, (void **)&to))) {
			for (DWORD index = 0; index < used; ++index)
				memcpy(to + (size_t)index * size, from + (size_t)origins[vertex_total + index] * size, size);
			own->lpVtbl->UnlockVertexBuffer(own);
		}
		if (SUCCEEDED(result) && SUCCEEDED(result = own->lpVtbl->LockAttributeBuffer(own, 0, &to_attributes))) {
			memcpy(to_attributes, &attributes[first], (end - first) * sizeof *attributes);
			own->lpVtbl->UnlockAttributeBuffer(own);
		}
		vertex_total += used;
	}
	start[pieces] = faces;
	if (SUCCEEDED(result) && SUCCEEDED(result = D3DXCreateBuffer(pieces * sizeof *list, out)))
		memcpy(ID3DXBuffer_GetBufferPointer(*out), list, pieces * sizeof *list);
	if (SUCCEEDED(result) && adjacency_out && SUCCEEDED(result = D3DXCreateBuffer(faces * 3 * sizeof(DWORD), adjacency_out))) {
		DWORD *const to = ID3DXBuffer_GetBufferPointer(*adjacency_out);
		for (DWORD piece = 0; piece < pieces; ++piece)
			for (DWORD edge = start[piece] * 3; edge < start[piece + 1] * 3; ++edge)
				to[edge] = adjacency_in[edge] >= start[piece] && adjacency_in[edge] < start[piece + 1] ? adjacency_in[edge] - start[piece] : NOWHERE;
	}
	if (SUCCEEDED(result) && face_out && SUCCEEDED(result = D3DXCreateBuffer(faces * sizeof(DWORD), face_out)))
		for (DWORD face = 0; face < faces; ++face)
			((DWORD *)ID3DXBuffer_GetBufferPointer(*face_out))[face] = face;
	if (SUCCEEDED(result) && vertex_out && SUCCEEDED(result = D3DXCreateBuffer(vertex_total * sizeof(DWORD), vertex_out)))
		memcpy(ID3DXBuffer_GetBufferPointer(*vertex_out), origins, vertex_total * sizeof(DWORD));
	if (SUCCEEDED(result))
		*count = pieces;
	else
		while (pieces--)
			list[pieces]->lpVtbl->Release(list[pieces]);
	if (attributes)
		in->lpVtbl->UnlockAttributeBuffer(in);
	if (from)
		in->lpVtbl->UnlockVertexBuffer(in);
	if (device)
		IDirect3DDevice9_Release(device);
	FREE(indices);
	FREE(place);
	FREE(start);
	FREE(origins);
	FREE(list);
	return result;
}
