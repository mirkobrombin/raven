/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Where a ray meets the triangles of a mesh. */
#include "mesh.h"

static HRESULT intersect(ID3DXBaseMesh *of, const DWORD *attribute, const D3DXVECTOR3 *from, const D3DXVECTOR3 *along, BOOL *hit, DWORD *face, FLOAT *u,
	FLOAT *v, FLOAT *distance, ID3DXBuffer **hits, DWORD *hit_count)
{
	D3DXINTERSECTINFO nearest = {NOWHERE, 0, 0, 0}, *all = NULL;
	DWORD count = 0, *attributes = NULL;
	ID3DXMesh *owner = NULL;
	if (hits)
		*hits = NULL;
	if (hit_count)
		*hit_count = 0;
	if (!of || !from || !along || !hit || (hits && !hit_count))
		return D3DERR_INVALIDCALL;
	*hit = FALSE;
	const DWORD faces = of->lpVtbl->GetNumFaces(of);
	DWORD *const indices = read_indices(of);
	D3DXVECTOR3 *const places = read_positions(of);
	HRESULT result = indices && places ? D3D_OK : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && attribute && SUCCEEDED(result = of->lpVtbl->QueryInterface(of, &IID_ID3DXMesh, (void **)&owner)))
		result = owner->lpVtbl->LockAttributeBuffer(owner, D3DLOCK_READONLY, &attributes);
	if (SUCCEEDED(result) && hits && !(all = ALLOC(faces * sizeof *all)))
		result = E_OUTOFMEMORY;
	for (DWORD index = 0; SUCCEEDED(result) && index < faces; ++index) {
		const DWORD *const corners = &indices[index * 3];
		D3DXINTERSECTINFO own = {index, 0, 0, 0};
		if ((attributes && attributes[index] != *attribute) ||
			!D3DXIntersectTri(&places[corners[0]], &places[corners[1]], &places[corners[2]], from, along, &own.U, &own.V, &own.Dist))
			continue;
		if (all)
			all[count] = own;
		if (!count++ || own.Dist < nearest.Dist)
			nearest = own;
	}
	if (SUCCEEDED(result) && all && count && SUCCEEDED(result = D3DXCreateBuffer(count * sizeof *all, hits)))
		memcpy(ID3DXBuffer_GetBufferPointer(*hits), all, count * sizeof *all);
	if (SUCCEEDED(result) && count) {
		*hit = TRUE;
		if (face)
			*face = nearest.FaceIndex;
		if (u)
			*u = nearest.U;
		if (v)
			*v = nearest.V;
		if (distance)
			*distance = nearest.Dist;
	}
	if (SUCCEEDED(result) && hit_count)
		*hit_count = count;
	if (attributes)
		owner->lpVtbl->UnlockAttributeBuffer(owner);
	if (owner)
		owner->lpVtbl->Release(owner);
	FREE(all);
	FREE(places);
	FREE(indices);
	return result;
}

HRESULT WINAPI D3DXIntersect(ID3DXBaseMesh *of, const D3DXVECTOR3 *from, const D3DXVECTOR3 *along, BOOL *hit, DWORD *face, FLOAT *u, FLOAT *v,
	FLOAT *distance, ID3DXBuffer **hits, DWORD *hit_count)
{
	return intersect(of, NULL, from, along, hit, face, u, v, distance, hits, hit_count);
}

HRESULT WINAPI D3DXIntersectSubset(ID3DXBaseMesh *of, DWORD attribute, const D3DXVECTOR3 *from, const D3DXVECTOR3 *along, BOOL *hit, DWORD *face, FLOAT *u,
	FLOAT *v, FLOAT *distance, ID3DXBuffer **hits, DWORD *hit_count)
{
	return intersect(of, &attribute, from, along, hit, face, u, v, distance, hits, hit_count);
}
