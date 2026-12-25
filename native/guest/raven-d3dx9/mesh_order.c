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
