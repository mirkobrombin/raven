/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Orders of triangles and vertices that a device draws fast, and strips. */
#include "mesh.h"

enum { CACHE = 32 };

/* How much a vertex in the cache, with this many triangles left, is worth using next. */
static float worth(INT place, DWORD left)
{
	if (!left)
		return -1;
	float value = 0;
	if (place >= 0 && place < 3)
		value = 0.75f;
	else if (place >= 3) {
		const float rest = 1 - (float)(place - 3) / (CACHE - 3);
		value = rest * root(rest);
	}
	/* Vertices that few triangles still need go first, or they are left alone at the end. */
	return value + 2 / root((float)left);
}

HRESULT order_faces(const DWORD *indices, UINT faces, UINT vertices, DWORD *order)
{
	DWORD cache[CACHE + 3], cached = 0;
	DWORD *const start = ALLOC(((size_t)vertices + 1) * sizeof *start), *const left = ALLOC(MAX(vertices, 1) * sizeof *left);
	DWORD *const users = ALLOC(MAX(faces, 1) * 3 * sizeof *users);
	INT *const place = ALLOC(MAX(vertices, 1) * sizeof *place);
	BYTE *const done = ALLOC(MAX(faces, 1));
	if (!start || !left || !users || !place || !done) {
		FREE(start);
		FREE(left);
		FREE(users);
		FREE(place);
		FREE(done);
		return E_OUTOFMEMORY;
	}
	for (UINT corner = 0; corner < faces * 3; ++corner)
		++left[indices[corner]];
	for (UINT index = 0; index < vertices; ++index) {
		start[index + 1] = start[index] + left[index];
		left[index] = 0;
		place[index] = -1;
	}
	for (UINT corner = 0; corner < faces * 3; ++corner)
		users[start[indices[corner]] + left[indices[corner]]++] = corner / 3;
	for (UINT made = 0, fresh = 0; made < faces; ++made) {
		DWORD best = NOWHERE;
		float most = -1;
		/* The next face is one that touches the cache, or else the first that is left. */
		for (DWORD at = 0; at < cached; ++at)
			for (DWORD user = 0; user < left[cache[at]]; ++user) {
				const DWORD face = users[start[cache[at]] + user];
				float total = 0;
				for (UINT corner = 0; corner < 3; ++corner)
					total += worth(place[indices[face * 3 + corner]], left[indices[face * 3 + corner]]);
				if (total > most) {
					most = total;
					best = face;
				}
			}
		if (best == NOWHERE) {
			while (done[fresh])
				++fresh;
			best = fresh;
		}
		order[made] = best;
		done[best] = 1;
		DWORD kept[CACHE + 3], count = 0;
		for (UINT corner = 0; corner < 3; ++corner) {
			const DWORD vertex = indices[best * 3 + corner];
			for (DWORD user = 0; user < left[vertex]; ++user)
				if (users[start[vertex] + user] == best) {
					users[start[vertex] + user] = users[start[vertex] + --left[vertex]];
					break;
				}
			if ((!corner || vertex != indices[best * 3]) && (corner < 2 || vertex != indices[best * 3 + 1]))
				kept[count++] = vertex;
		}
		for (DWORD at = 0; at < cached; ++at)
			if (cache[at] != indices[best * 3] && cache[at] != indices[best * 3 + 1] && cache[at] != indices[best * 3 + 2])
				kept[count++] = cache[at];
		for (DWORD at = 0; at < cached; ++at)
			place[cache[at]] = -1;
		cached = MIN(count, CACHE);
		for (DWORD at = 0; at < cached; ++at) {
			cache[at] = kept[at];
			place[kept[at]] = (INT)at;
		}
	}
	FREE(start);
	FREE(left);
	FREE(users);
	FREE(place);
	FREE(done);
	return D3D_OK;
}

static DWORD *widen(const void *indices, UINT count, UINT vertices, BOOL wide)
{
	DWORD *const own = ALLOC(MAX(count, 1) * sizeof *own);
	for (UINT index = 0; own && index < count; ++index) {
		own[index] = wide ? ((const DWORD *)indices)[index] : ((const WORD *)indices)[index];
		if (own[index] >= vertices) {
			FREE(own);
			return NULL;
		}
	}
	return own;
}

HRESULT WINAPI D3DXOptimizeFaces(const void *indices, UINT faces, UINT vertices, BOOL wide, DWORD *remap)
{
	if (!indices || !faces || !vertices || !remap || (!wide && faces >= 0x8000))
		return D3DERR_INVALIDCALL;
	DWORD *const own = widen(indices, faces * 3, vertices, wide);
	const HRESULT result = own ? order_faces(own, faces, vertices, remap) : D3DERR_INVALIDCALL;
	FREE(own);
	return result;
}

/* The vertices in the order the faces first use them; those no face uses are nowhere, at the end. */
HRESULT WINAPI D3DXOptimizeVertices(const void *indices, UINT faces, UINT vertices, BOOL wide, DWORD *remap)
{
	UINT count = 0;
	if (!indices || !faces || !vertices || !remap || (!wide && faces >= 0x8000))
		return D3DERR_INVALIDCALL;
	DWORD *const own = widen(indices, faces * 3, vertices, wide);
	BYTE *const seen = ALLOC(vertices);
	if (own && seen) {
		for (UINT corner = 0; corner < faces * 3; ++corner)
			if (!seen[own[corner]]) {
				seen[own[corner]] = 1;
				remap[count++] = own[corner];
			}
		while (count < vertices)
			remap[count++] = NOWHERE;
	}
	FREE(seen);
	FREE(own);
	return own && seen ? D3D_OK : E_OUTOFMEMORY;
}

/* ---- strips ---- */

typedef struct {
	DWORD *indices, *lengths;
	DWORD count, strips;
} strip_list;

/* Strips of the faces of a subset: each goes on while a neighbour shares its last edge and turns the right way. */
static HRESULT make_strips(ID3DXBaseMesh *of, DWORD attribute, strip_list *out)
{
	ID3DXMesh *owner = NULL;
	DWORD *attributes = NULL;
	memset(out, 0, sizeof *out);
	const DWORD faces = of->lpVtbl->GetNumFaces(of), vertices = of->lpVtbl->GetNumVertices(of);
	DWORD *const indices = read_indices(of), *const adjacency = ALLOC(faces * 3 * sizeof *adjacency);
	BYTE *const done = ALLOC(faces);
	out->indices = ALLOC(faces * 3 * sizeof *out->indices);
	out->lengths = ALLOC(faces * sizeof *out->lengths);
	HRESULT result = indices && adjacency && done && out->indices && out->lengths ? join_faces(indices, faces, vertices, NULL, adjacency) : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && SUCCEEDED(result = of->lpVtbl->QueryInterface(of, &IID_ID3DXMesh, (void **)&owner)))
		result = owner->lpVtbl->LockAttributeBuffer(owner, D3DLOCK_READONLY, &attributes);
	for (DWORD first = 0; SUCCEEDED(result) && first < faces; ++first) {
		if (done[first] || attributes[first] != attribute)
			continue;
		DWORD face = first, length = 1;
		UINT corner = 0;
		/* The strip leaves by the edge from the second corner to the third: turn the first face so that it has a neighbour there. */
		for (UINT turn = 0; turn < 3; ++turn) {
			const DWORD next = adjacency[first * 3 + (turn + 1) % 3];
			if (next < faces && !done[next] && attributes[next] == attribute) {
				corner = turn;
				break;
			}
		}
		DWORD *strip = out->indices + out->count;
		for (UINT part = 0; part < 3; ++part)
			*strip++ = indices[first * 3 + (corner + part) % 3];
		done[first] = 1;
		for (UINT edge = (corner + 1) % 3;; ++length) {
			const DWORD next = adjacency[face * 3 + edge];
			if (next >= faces || done[next] || attributes[next] != attribute)
				break;
			UINT back = 0;
			while (back < 3 && adjacency[next * 3 + back] != face)
				++back;
			if (back == 3)
				break;
			const DWORD fresh = indices[next * 3 + (back + 2) % 3];
			done[next] = 1;
			/* The faces of a strip turn one way and the other: the next edge is the one that has the last two corners. */
			edge = length % 2 ? (back + 2) % 3 : (back + 1) % 3;
			*strip++ = fresh;
			face = next;
		}
		out->lengths[out->strips++] = length;
		out->count += length + 2;
	}
	if (attributes)
		owner->lpVtbl->UnlockAttributeBuffer(owner);
	if (owner)
		owner->lpVtbl->Release(owner);
	FREE(indices);
	FREE(adjacency);
	FREE(done);
	return result;
}

static HRESULT strip_buffer(ID3DXBaseMesh *of, const DWORD *indices, DWORD count, DWORD options, IDirect3DIndexBuffer9 **out)
{
	IDirect3DDevice9 *device;
	void *data;
	const BOOL wide = (of->lpVtbl->GetOptions(of) & D3DXMESH_32BIT) != 0;
	HRESULT result = of->lpVtbl->GetDevice(of, &device);
	if (FAILED(result))
		return result;
	result = IDirect3DDevice9_CreateIndexBuffer(device, MAX(count, 1) * (wide ? 4 : 2), options & D3DXMESH_IB_WRITEONLY ? D3DUSAGE_WRITEONLY : 0,
		wide ? D3DFMT_INDEX32 : D3DFMT_INDEX16, options & D3DXMESH_IB_SYSTEMMEM ? D3DPOOL_SYSTEMMEM : options & D3DXMESH_IB_MANAGED ? D3DPOOL_MANAGED :
		D3DPOOL_DEFAULT, out, NULL);
	IDirect3DDevice9_Release(device);
	if (FAILED(result) || FAILED(result = IDirect3DIndexBuffer9_Lock(*out, 0, 0, &data, 0)))
		return result;
	for (DWORD index = 0; index < count; ++index)
		if (wide)
			((DWORD *)data)[index] = indices[index];
		else
			((WORD *)data)[index] = (WORD)indices[index];
	return IDirect3DIndexBuffer9_Unlock(*out);
}

HRESULT WINAPI D3DXConvertMeshSubsetToStrips(ID3DXBaseMesh *of, DWORD attribute, DWORD options, IDirect3DIndexBuffer9 **out, DWORD *count,
	ID3DXBuffer **lengths, DWORD *strips)
{
	strip_list own;
	if (!of || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	HRESULT result = make_strips(of, attribute, &own);
	if (SUCCEEDED(result))
		result = strip_buffer(of, own.indices, own.count, options, out);
	if (SUCCEEDED(result) && lengths && SUCCEEDED(result = D3DXCreateBuffer(own.strips * sizeof *own.lengths, lengths)))
		memcpy(ID3DXBuffer_GetBufferPointer(*lengths), own.lengths, own.strips * sizeof *own.lengths);
	if (SUCCEEDED(result) && count)
		*count = own.count;
	if (SUCCEEDED(result) && strips)
		*strips = own.strips;
	FREE(own.indices);
	FREE(own.lengths);
	return result;
}

/* One strip of all: triangles without a surface lead from each to the next, an even number of them so that its faces keep their side. */
HRESULT WINAPI D3DXConvertMeshSubsetToSingleStrip(ID3DXBaseMesh *of, DWORD attribute, DWORD options, IDirect3DIndexBuffer9 **out, DWORD *count)
{
	strip_list own;
	DWORD total = 0;
	if (!of || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	HRESULT result = make_strips(of, attribute, &own);
	DWORD *const whole = SUCCEEDED(result) ? ALLOC((own.count + own.strips * 3 + 1) * sizeof *whole) : NULL;
	if (SUCCEEDED(result) && !whole)
		result = E_OUTOFMEMORY;
	const DWORD *from = own.indices;
	for (DWORD strip = 0; SUCCEEDED(result) && strip < own.strips; ++strip) {
		const DWORD length = own.lengths[strip] + 2;
		if (total) {
			whole[total] = whole[total - 1];
			++total;
			whole[total++] = *from;
			if (total % 2)
				whole[total++] = *from;
		}
		memcpy(whole + total, from, length * sizeof *from);
		total += length;
		from += length;
	}
	if (SUCCEEDED(result))
		result = strip_buffer(of, whole, total, options, out);
	if (SUCCEEDED(result) && count)
		*count = total;
	FREE(whole);
	FREE(own.indices);
	FREE(own.lengths);
	return result;
}
