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

static HRESULT WINAPI mesh_adjacency_to_points(ID3DXMesh *iface, const DWORD *adjacency, DWORD *points)
{
	const mesh *const self = SELF(iface);
	if (!adjacency || !points)
		return D3DERR_INVALIDCALL;
	DWORD *const indices = read_indices((ID3DXBaseMesh *)iface);
	if (!indices)
		return E_OUTOFMEMORY;
	for (DWORD index = 0; index < self->vertices; ++index)
		points[index] = index;
	for (DWORD face = 0; face < self->faces; ++face)
		for (UINT corner = 0; corner < 3; ++corner) {
			const DWORD other = adjacency[face * 3 + corner];
			UINT back = 0;
			if (other >= self->faces)
				continue;
			while (back < 3 && adjacency[other * 3 + back] != face)
				++back;
			if (back == 3)
				continue;
			/* The two edges run opposite ways. */
			const DWORD pairs[2][2] = {{indices[face * 3 + corner], indices[other * 3 + (back + 1) % 3]},
				{indices[face * 3 + (corner + 1) % 3], indices[other * 3 + back]}};
			for (UINT pair = 0; pair < 2; ++pair) {
				const DWORD a = lowest(points, pairs[pair][0]), b = lowest(points, pairs[pair][1]);
				points[MAX(a, b)] = MIN(a, b);
			}
		}
	for (DWORD index = 0; index < self->vertices; ++index)
		points[index] = lowest(points, index);
	FREE(indices);
	return D3D_OK;
}

typedef struct {
	D3DXVECTOR3 place;
	DWORD index;
} sorted_point;

static void sort_points(sorted_point *list, UINT count)
{
	/* Heaps need no more memory and no recursion. */
#define SINK(from, end) \
	for (UINT at = (from), child; (child = 2 * at + 1) < (end); at = child) { \
		if (child + 1 < (end) && list[child + 1].place.x > list[child].place.x) \
			++child; \
		if (list[at].place.x >= list[child].place.x) \
			break; \
		const sorted_point kept = list[at]; \
		list[at] = list[child]; \
		list[child] = kept; \
	}
	for (UINT index = count / 2; index--;)
		SINK(index, count)
	for (UINT end = count; end-- > 1;) {
		const sorted_point kept = list[0];
		list[0] = list[end];
		list[end] = kept;
		SINK(0, end)
	}
#undef SINK
}

static HRESULT WINAPI mesh_generate_adjacency(ID3DXMesh *iface, float epsilon, DWORD *adjacency)
{
	const mesh *const self = SELF(iface);
	if (!adjacency)
		return D3DERR_INVALIDCALL;
	D3DXVECTOR3 *const places = read_positions((ID3DXBaseMesh *)iface);
	sorted_point *const sorted = ALLOC(self->vertices * sizeof *sorted);
	DWORD *const points = ALLOC(self->vertices * sizeof *points);
	HRESULT result = places && sorted && points ? D3D_OK : E_OUTOFMEMORY;
	if (SUCCEEDED(result)) {
		for (DWORD index = 0; index < self->vertices; ++index) {
			sorted[index].place = places[index];
			sorted[index].index = points[index] = index;
		}
		sort_points(sorted, self->vertices);
		for (DWORD index = 0; index < self->vertices; ++index)
			for (DWORD other = index + 1; other < self->vertices && sorted[other].place.x - sorted[index].place.x <= epsilon; ++other)
				if (fabs(sorted[other].place.y - sorted[index].place.y) <= epsilon && fabs(sorted[other].place.z - sorted[index].place.z) <= epsilon) {
					const DWORD a = lowest(points, sorted[index].index), b = lowest(points, sorted[other].index);
					points[MAX(a, b)] = MIN(a, b);
				}
		for (DWORD index = 0; index < self->vertices; ++index)
			points[index] = lowest(points, index);
		result = mesh_points_to_adjacency(iface, points, adjacency);
	}
	FREE(places);
	FREE(sorted);
	FREE(points);
	return result;
}

/* ---- copies ---- */

static HRESULT WINAPI mesh_clone(ID3DXMesh *iface, DWORD options, const D3DVERTEXELEMENT9 *declaration, IDirect3DDevice9 *device, ID3DXMesh **out)
{
	const mesh *const self = SELF(iface);
	ID3DXMesh *made;
	BYTE *from, *to;
	if (!out || !declaration || !device)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	HRESULT result = D3DXCreateMesh(self->faces, self->vertices, options & ~D3DXMESH_VB_SHARE, declaration, device, &made);
	if (FAILED(result))
		return result;
	mesh *const own = SELF(made);
	DWORD *const indices = read_indices((ID3DXBaseMesh *)iface);
	result = indices ? write_indices((ID3DXBaseMesh *)made, indices) : E_OUTOFMEMORY;
	FREE(indices);
	const BOOL same = D3DXGetDeclLength(self->declaration) == D3DXGetDeclLength(own->declaration) &&
		!memcmp(self->declaration, own->declaration, D3DXGetDeclLength(own->declaration) * sizeof *declaration);
	if (SUCCEEDED(result) && same && options & D3DXMESH_VB_SHARE) {
		IDirect3DVertexBuffer9_Release(own->vertex_buffer);
		own->vertex_buffer = self->vertex_buffer;
		IDirect3DVertexBuffer9_AddRef(own->vertex_buffer);
	} else if (SUCCEEDED(result) && SUCCEEDED(result = mesh_lock_vertices(iface, D3DLOCK_READONLY, (void **)&from))) {
		result = mesh_lock_vertices(made, 0, (void **)&to);
		if (SUCCEEDED(result) && same) {
			memcpy(to, from, (size_t)self->vertices * self->vertex_size);
		} else if (SUCCEEDED(result)) {
			memset(to, 0, (size_t)own->vertices * own->vertex_size);
			for (const D3DVERTEXELEMENT9 *into = own->declaration; into->Stream != 0xff; ++into) {
				const D3DVERTEXELEMENT9 *const source = find_element(self->declaration, into->Usage, into->UsageIndex);
				for (DWORD index = 0; source && index < self->vertices; ++index) {
					const BYTE *const old = from + (size_t)index * self->vertex_size + source->Offset;
					BYTE *const new = to + (size_t)index * own->vertex_size + into->Offset;
					D3DXVECTOR4 value;
					if (source->Type == into->Type) {
						memcpy(new, old, element_size(into->Type));
						continue;
					}
					read_element(old, source->Type, &value);
					write_element(new, into->Type, &value);
				}
			}
		}
		if (SUCCEEDED(result))
			mesh_unlock_vertices(made);
		mesh_unlock_vertices(iface);
	}
	memcpy(own->attributes, self->attributes, self->faces * sizeof *own->attributes);
	if (SUCCEEDED(result))
		result = mesh_set_table(made, self->table, self->table_size);
	if (FAILED(result)) {
		mesh_release(made);
		return result;
	}
	*out = made;
	return D3D_OK;
}

static HRESULT WINAPI mesh_clone_fvf(ID3DXMesh *iface, DWORD options, DWORD fvf, IDirect3DDevice9 *device, ID3DXMesh **out)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	const HRESULT result = D3DXDeclaratorFromFVF(fvf, declaration);
	return FAILED(result) ? result : mesh_clone(iface, options, declaration, device, out);
}

/* The values keep their places and sizes: only what they are for changes. */
static HRESULT WINAPI mesh_update_semantics(ID3DXMesh *iface, D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE])
{
	mesh *const self = SELF(iface);
	IDirect3DVertexDeclaration9 *made;
	if (!declaration)
		return D3DERR_INVALIDCALL;
	const UINT count = D3DXGetDeclLength(declaration);
	if (count >= MAX_FVF_DECL_SIZE || D3DXGetDeclVertexSize(declaration, 0) != self->vertex_size)
		return D3DERR_INVALIDCALL;
	const HRESULT result = IDirect3DDevice9_CreateVertexDeclaration(self->device, declaration, &made);
	if (FAILED(result))
		return result;
	IDirect3DVertexDeclaration9_Release(self->vertex_declaration);
	self->vertex_declaration = made;
	memcpy(self->declaration, declaration, (count + 1) * sizeof *declaration);
	if (FAILED(D3DXFVFFromDeclarator(declaration, &self->fvf)))
		self->fvf = 0;
	return D3D_OK;
}

/* ---- order ---- */

/* What Optimize makes: which face and vertex of the old mesh each of the new one is. */
typedef struct {
	DWORD *faces, *vertices, *indices;
	DWORD vertex_count;
} new_order;

static void free_order(new_order *own)
{
	FREE(own->faces);
	FREE(own->vertices);
	FREE(own->indices);
}

static HRESULT plan_order(const mesh *self, DWORD flags, const DWORD *indices, new_order *out)
{
	const BOOL grouped = (flags & (D3DXMESHOPT_ATTRSORT | D3DXMESHOPT_VERTEXCACHE | D3DXMESHOPT_STRIPREORDER)) != 0;
	const BOOL cached = (flags & (D3DXMESHOPT_VERTEXCACHE | D3DXMESHOPT_STRIPREORDER)) != 0;
	const DWORD corners = self->faces * 3;
	out->faces = ALLOC(self->faces * sizeof *out->faces);
	out->indices = ALLOC(corners * sizeof *out->indices);
	out->vertices = ALLOC(MAX(self->vertices, corners) * sizeof *out->vertices);
	DWORD *const place = ALLOC(self->vertices * sizeof *place), *const spare = ALLOC(self->faces * sizeof *spare);
	HRESULT result = out->faces && out->indices && out->vertices && place && spare ? D3D_OK : E_OUTOFMEMORY;
	for (DWORD face = 0; SUCCEEDED(result) && face < self->faces; ++face)
		out->faces[face] = face;
	if (SUCCEEDED(result) && grouped)
		/* Merging keeps the order of the faces of a subset. */
		for (DWORD width = 1; width < self->faces; width *= 2) {
			for (DWORD start = 0; start < self->faces; start += 2 * width) {
				DWORD a = start, b = MIN(start + width, self->faces);
				const DWORD middle = b, end = MIN(start + 2 * width, self->faces);
				for (DWORD at = start; at < end; ++at)
					spare[at] = a < middle && (b >= end || self->attributes[out->faces[a]] <= self->attributes[out->faces[b]]) ? out->faces[a++] : out->faces[b++];
			}
			memcpy(out->faces, spare, self->faces * sizeof *spare);
		}
	for (DWORD start = 0, end; SUCCEEDED(result) && cached && start < self->faces; start = end) {
		for (end = start + 1; end < self->faces && self->attributes[out->faces[end]] == self->attributes[out->faces[start]];)
			++end;
		DWORD *const group = ALLOC((end - start) * 4 * sizeof *group);
		if (!group) {
			result = E_OUTOFMEMORY;
			break;
		}
		for (DWORD face = start; face < end; ++face)
			memcpy(&group[(face - start) * 3], &indices[out->faces[face] * 3], 3 * sizeof *indices);
		result = order_faces(group, end - start, self->vertices, group + (end - start) * 3);
		for (DWORD face = start; SUCCEEDED(result) && face < end; ++face)
			spare[face] = out->faces[start + group[(end - start) * 3 + face - start]];
		if (SUCCEEDED(result))
			memcpy(&out->faces[start], &spare[start], (end - start) * sizeof *spare);
		FREE(group);
	}
	if (SUCCEEDED(result) && flags & D3DXMESHOPT_IGNOREVERTS) {
		out->vertex_count = self->vertices;
		for (DWORD index = 0; index < self->vertices; ++index)
			out->vertices[index] = index;
		for (DWORD corner = 0; corner < corners; ++corner)
			out->indices[corner] = indices[out->faces[corner / 3] * 3 + corner % 3];
	} else if (SUCCEEDED(result) && !grouped) {
		/* The vertices no face uses go; the others keep their order. */
		memset(place, 0xff, self->vertices * sizeof *place);
		for (DWORD corner = 0; corner < corners; ++corner)
			place[indices[corner]] = 0;
		for (DWORD index = 0; index < self->vertices; ++index)
			if (!place[index]) {
				out->vertices[out->vertex_count] = index;
				place[index] = out->vertex_count++;
			}
		for (DWORD corner = 0; corner < corners; ++corner)
			out->indices[corner] = place[indices[corner]];
	} else if (SUCCEEDED(result)) {
		/* The vertices follow the faces; one that more subsets use has a copy in each. */
		memset(place, 0xff, self->vertices * sizeof *place);
		for (DWORD corner = 0; corner < corners; ++corner) {
			const DWORD face = corner / 3, old = indices[out->faces[face] * 3 + corner % 3];
			if (!(corner % 3) && face && !(flags & D3DXMESHOPT_DONOTSPLIT) && self->attributes[out->faces[face]] != self->attributes[out->faces[face - 1]])
				memset(place, 0xff, self->vertices * sizeof *place);
			if (place[old] == NOWHERE) {
				out->vertices[out->vertex_count] = old;
				place[old] = out->vertex_count++;
			}
			out->indices[corner] = place[old];
		}
	}
	FREE(place);
	FREE(spare);
	return result;
}

static HRESULT make_table(mesh *self, const DWORD *indices)
{
	DWORD count = 0;
	for (DWORD face = 0; face < self->faces; ++face)
		count += !face || self->attributes[face] != self->attributes[face - 1];
	D3DXATTRIBUTERANGE *const table = ALLOC(MAX(count, 1) * sizeof *table), *own = table - 1;
	if (!table)
		return E_OUTOFMEMORY;
	for (DWORD face = 0; face < self->faces; ++face) {
		if (!face || self->attributes[face] != self->attributes[face - 1])
			*++own = (D3DXATTRIBUTERANGE){self->attributes[face], face, 0, NOWHERE, 0};
		++own->FaceCount;
		for (UINT corner = 0; corner < 3; ++corner) {
			const DWORD index = indices[face * 3 + corner], end = own->VertexStart == NOWHERE ? 0 : own->VertexStart + own->VertexCount;
			own->VertexStart = MIN(own->VertexStart, index);
			own->VertexCount = MAX(end, index + 1) - own->VertexStart;
		}
	}
	FREE(self->table);
	self->table = table;
	self->table_size = count;
	return D3D_OK;
}

static HRESULT WINAPI mesh_optimize(ID3DXMesh *iface, DWORD flags, const DWORD *adjacency_in, DWORD *adjacency_out, DWORD *face_remap,
	ID3DXBuffer **vertex_remap, ID3DXMesh **out)
{
	const mesh *const self = SELF(iface);
	new_order order = {0};
	ID3DXMesh *made = NULL;
	BYTE *from, *to;
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	if (vertex_remap)
		*vertex_remap = NULL;
	if (flags & D3DXMESHOPT_VERTEXCACHE && flags & D3DXMESHOPT_STRIPREORDER)
		return D3DERR_INVALIDCALL;
	DWORD *const indices = read_indices((ID3DXBaseMesh *)iface);
	HRESULT result = indices ? plan_order(self, flags, indices, &order) : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && !order.vertex_count)
		result = D3DERR_INVALIDCALL;
	DWORD options = (flags & 0x1ffff) ? flags & 0x1ffff : self->options;
	if (SUCCEEDED(result) && order.vertex_count > 0xffff)
		options |= D3DXMESH_32BIT;
	if (SUCCEEDED(result))
		result = D3DXCreateMesh(self->faces, order.vertex_count, options & ~D3DXMESH_VB_SHARE, self->declaration, self->device, &made);
	if (SUCCEEDED(result))
		result = write_indices((ID3DXBaseMesh *)made, order.indices);
	if (SUCCEEDED(result) && SUCCEEDED(result = mesh_lock_vertices(iface, D3DLOCK_READONLY, (void **)&from))) {
		result = mesh_lock_vertices(made, 0, (void **)&to);
		for (DWORD index = 0; SUCCEEDED(result) && index < order.vertex_count; ++index)
			memcpy(to + (size_t)index * self->vertex_size, from + (size_t)order.vertices[index] * self->vertex_size, self->vertex_size);
		if (SUCCEEDED(result))
			mesh_unlock_vertices(made);
		mesh_unlock_vertices(iface);
	}
	for (DWORD face = 0; SUCCEEDED(result) && face < self->faces; ++face)
		SELF(made)->attributes[face] = self->attributes[order.faces[face]];
	if (SUCCEEDED(result) && flags & (D3DXMESHOPT_ATTRSORT | D3DXMESHOPT_VERTEXCACHE | D3DXMESHOPT_STRIPREORDER))
		result = make_table(SELF(made), order.indices);
	if (SUCCEEDED(result) && adjacency_out) {
		DWORD *const old = ALLOC(self->faces * 4 * sizeof *old), *const place = old + self->faces * 3;
		if (!old)
			result = E_OUTOFMEMORY;
		else if (adjacency_in)
			memcpy(old, adjacency_in, self->faces * 3 * sizeof *old);
		else
			result = join_faces(indices, self->faces, self->vertices, NULL, old);
		for (DWORD face = 0; SUCCEEDED(result) && face < self->faces; ++face)
			place[order.faces[face]] = face;
		for (DWORD edge = 0; SUCCEEDED(result) && edge < self->faces * 3; ++edge) {
			const DWORD other = old[order.faces[edge / 3] * 3 + edge % 3];
			adjacency_out[edge] = other < self->faces ? place[other] : NOWHERE;
		}
		FREE(old);
	}
	if (SUCCEEDED(result) && face_remap)
		memcpy(face_remap, order.faces, self->faces * sizeof *face_remap);
	if (SUCCEEDED(result) && vertex_remap && SUCCEEDED(result = D3DXCreateBuffer(order.vertex_count * sizeof(DWORD), vertex_remap)))
		memcpy(ID3DXBuffer_GetBufferPointer(*vertex_remap), order.vertices, order.vertex_count * sizeof(DWORD));
	if (SUCCEEDED(result))
		*out = made;
	else if (made)
		mesh_release(made);
	free_order(&order);
	FREE(indices);
	return result;
}

static HRESULT WINAPI mesh_optimize_inplace(ID3DXMesh *iface, DWORD flags, const DWORD *adjacency_in, DWORD *adjacency_out, DWORD *face_remap,
	ID3DXBuffer **vertex_remap)
{
	mesh *const self = SELF(iface);
	ID3DXMesh *made;
	const HRESULT result = mesh_optimize(iface, flags & ~0x1ffffu, adjacency_in, adjacency_out, face_remap, vertex_remap, &made);
	if (FAILED(result))
		return result;
	/* The two trade what they hold: the old parts go with the new object. */
	mesh *const own = SELF(made);
#define TRADE(field) do { __typeof__(self->field) kept = self->field; self->field = own->field; own->field = kept; } while (0)
	TRADE(vertices);
	TRADE(options);
	TRADE(vertex_buffer);
	TRADE(index_buffer);
	TRADE(attributes);
	TRADE(table);
	TRADE(table_size);
#undef TRADE
	mesh_release(made);
	return D3D_OK;
}

/* ---- making one ---- */

HRESULT WINAPI D3DXCreateMesh(DWORD faces, DWORD vertices, DWORD options, const D3DVERTEXELEMENT9 *declaration, IDirect3DDevice9 *device, ID3DXMesh **out)
{
	static ID3DXMeshVtbl methods = {mesh_query, mesh_add, mesh_release, mesh_draw, mesh_faces, mesh_vertices, mesh_fvf, mesh_declaration, mesh_vertex_size,
		mesh_options, mesh_device, mesh_clone_fvf, mesh_clone, mesh_vertex_buffer, mesh_index_buffer, mesh_lock_vertices, mesh_unlock_vertices,
		mesh_lock_indices, mesh_unlock_indices, mesh_table, mesh_points_to_adjacency, mesh_adjacency_to_points, mesh_generate_adjacency,
		mesh_update_semantics, mesh_lock_attributes, mesh_unlock_attributes, mesh_optimize, mesh_optimize_inplace, mesh_set_table};
	if (!faces || !vertices || !declaration || !device || !out || (vertices > 0x10000 && !(options & D3DXMESH_32BIT)))
		return D3DERR_INVALIDCALL;
	const UINT count = D3DXGetDeclLength(declaration);
	if (!count || count >= MAX_FVF_DECL_SIZE)
		return D3DERR_INVALIDCALL;
	for (UINT index = 0; index < count; ++index)
		if (declaration[index].Stream)
			return D3DERR_INVALIDCALL;
	mesh *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DXMesh_iface.lpVtbl = &methods;
	self->references = 1;
	self->device = device;
	IDirect3DDevice9_AddRef(device);
	self->faces = faces;
	self->vertices = vertices;
	self->options = options;
	memcpy(self->declaration, declaration, (count + 1) * sizeof *declaration);
	if (FAILED(D3DXFVFFromDeclarator(declaration, &self->fvf)))
		self->fvf = 0;
	self->vertex_size = D3DXGetDeclVertexSize(declaration, 0);
	self->attributes = ALLOC(faces * sizeof *self->attributes);
	const DWORD shared = (options & D3DXMESH_DONOTCLIP ? D3DUSAGE_DONOTCLIP : 0) | (options & D3DXMESH_POINTS ? D3DUSAGE_POINTS : 0) |
		(options & D3DXMESH_RTPATCHES ? D3DUSAGE_RTPATCHES : 0) | (options & D3DXMESH_NPATCHES ? D3DUSAGE_NPATCHES : 0);
	const DWORD vertex_usage = shared | (options & D3DXMESH_VB_WRITEONLY ? D3DUSAGE_WRITEONLY : 0) | (options & D3DXMESH_VB_DYNAMIC ? D3DUSAGE_DYNAMIC : 0) |
		(options & D3DXMESH_VB_SOFTWAREPROCESSING ? D3DUSAGE_SOFTWAREPROCESSING : 0);
	const DWORD index_usage = shared | (options & D3DXMESH_IB_WRITEONLY ? D3DUSAGE_WRITEONLY : 0) | (options & D3DXMESH_IB_DYNAMIC ? D3DUSAGE_DYNAMIC : 0) |
		(options & D3DXMESH_IB_SOFTWAREPROCESSING ? D3DUSAGE_SOFTWAREPROCESSING : 0);
	HRESULT result = self->attributes ? IDirect3DDevice9_CreateVertexDeclaration(device, declaration, &self->vertex_declaration) : E_OUTOFMEMORY;
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_CreateVertexBuffer(device, vertices * self->vertex_size, vertex_usage, self->fvf, options & D3DXMESH_VB_SYSTEMMEM ?
			D3DPOOL_SYSTEMMEM : options & D3DXMESH_VB_MANAGED ? D3DPOOL_MANAGED : D3DPOOL_DEFAULT, &self->vertex_buffer, NULL);
	if (SUCCEEDED(result))
		result = IDirect3DDevice9_CreateIndexBuffer(device, faces * 3 * INDEX_SIZE(options), index_usage, options & D3DXMESH_32BIT ? D3DFMT_INDEX32 :
			D3DFMT_INDEX16, options & D3DXMESH_IB_SYSTEMMEM ? D3DPOOL_SYSTEMMEM : options & D3DXMESH_IB_MANAGED ? D3DPOOL_MANAGED : D3DPOOL_DEFAULT,
			&self->index_buffer, NULL);
	if (FAILED(result)) {
		mesh_free(self);
		return result;
	}
	*out = &self->ID3DXMesh_iface;
	return D3D_OK;
}

HRESULT WINAPI D3DXCreateMeshFVF(DWORD faces, DWORD vertices, DWORD options, DWORD fvf, IDirect3DDevice9 *device, ID3DXMesh **out)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	const HRESULT result = D3DXDeclaratorFromFVF(fvf, declaration);
	return FAILED(result) ? result : D3DXCreateMesh(faces, vertices, options, declaration, device, out);
}
