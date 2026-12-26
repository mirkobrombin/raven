/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Bounds of points, and where a ray meets boxes, spheres and triangles. */
#include "mesh.h"

HRESULT WINAPI D3DXComputeBoundingBox(const D3DXVECTOR3 *points, DWORD count, DWORD stride, D3DXVECTOR3 *low, D3DXVECTOR3 *high)
{
	if (!points || !low || !high)
		return D3DERR_INVALIDCALL;
	*low = *high = *points;
	for (DWORD index = 1; index < count; ++index) {
		const D3DXVECTOR3 *const own = (const D3DXVECTOR3 *)((const BYTE *)points + (size_t)index * stride);
		D3DXVec3Minimize(low, low, own);
		D3DXVec3Maximize(high, high, own);
	}
	return D3D_OK;
}

/* The sphere is around the middle of the points. */
HRESULT WINAPI D3DXComputeBoundingSphere(const D3DXVECTOR3 *points, DWORD count, DWORD stride, D3DXVECTOR3 *center, FLOAT *radius)
{
	float square = 0;
	if (!points || !center || !radius)
		return D3DERR_INVALIDCALL;
	*center = (D3DXVECTOR3){0, 0, 0};
	for (DWORD index = 0; index < count; ++index) {
		const D3DXVECTOR3 *const own = (const D3DXVECTOR3 *)((const BYTE *)points + (size_t)index * stride);
		D3DXVec3Add(center, center, own);
	}
	D3DXVec3Scale(center, center, 1.0f / count);
	for (DWORD index = 0; index < count; ++index) {
		D3DXVECTOR3 away;
		D3DXVec3Subtract(&away, (const D3DXVECTOR3 *)((const BYTE *)points + (size_t)index * stride), center);
		square = MAX(square, D3DXVec3LengthSq(&away));
	}
	*radius = root(square);
	return D3D_OK;
}

BOOL WINAPI D3DXBoxBoundProbe(const D3DXVECTOR3 *low, const D3DXVECTOR3 *high, const D3DXVECTOR3 *from, const D3DXVECTOR3 *along)
{
	const float *const lows = &low->x, *const highs = &high->x, *const start = &from->x, *const way = &along->x;
	float first = 0, last = INFINITY;
	for (UINT axis = 0; axis < 3; ++axis) {
		if (!way[axis]) {
			if (start[axis] < lows[axis] || start[axis] > highs[axis])
				return FALSE;
			continue;
		}
		const float a = (lows[axis] - start[axis]) / way[axis], b = (highs[axis] - start[axis]) / way[axis];
		first = MAX(first, MIN(a, b));
		last = MIN(last, MAX(a, b));
	}
	return first <= last;
}

BOOL WINAPI D3DXSphereBoundProbe(const D3DXVECTOR3 *center, FLOAT radius, const D3DXVECTOR3 *from, const D3DXVECTOR3 *along)
{
	D3DXVECTOR3 away;
	D3DXVec3Subtract(&away, from, center);
	const float a = D3DXVec3LengthSq(along), b = D3DXVec3Dot(&away, along), c = D3DXVec3LengthSq(&away) - radius * radius;
	const float inside = b * b - a * c;
	/* The far end of the chord is ahead. */
	return inside > 0 && root(inside) > b;
}

BOOL WINAPI D3DXIntersectTri(const D3DXVECTOR3 *a, const D3DXVECTOR3 *b, const D3DXVECTOR3 *c, const D3DXVECTOR3 *from, const D3DXVECTOR3 *along,
	FLOAT *u, FLOAT *v, FLOAT *distance)
{
	D3DXVECTOR3 first, second, across, away, turned;
	D3DXVec3Subtract(&first, b, a);
	D3DXVec3Subtract(&second, c, a);
	D3DXVec3Cross(&across, along, &second);
	const float scale = D3DXVec3Dot(&first, &across);
	if (!scale)
		return FALSE;
	D3DXVec3Subtract(&away, from, a);
	D3DXVec3Cross(&turned, &away, &first);
	const float x = D3DXVec3Dot(&away, &across) / scale, y = D3DXVec3Dot(along, &turned) / scale, t = D3DXVec3Dot(&second, &turned) / scale;
	if (!(x >= 0 && y >= 0 && x + y <= 1 && t >= 0))
		return FALSE;
	if (u)
		*u = x;
	if (v)
		*v = y;
	if (distance)
		*distance = t;
	return TRUE;
}

/* How a patch with this many segments on each side is cut. */

HRESULT WINAPI D3DXRectPatchSize(const FLOAT *segments, DWORD *triangles, DWORD *vertices)
{
	if (!segments || !triangles || !vertices)
		return D3DERR_INVALIDCALL;
	const UINT across = (UINT)ceil(MAX(segments[0], segments[2])), down = (UINT)ceil(MAX(segments[1], segments[3]));
	*triangles = across * down * 2;
	*vertices = (across + 1) * (down + 1);
	return D3D_OK;
}

HRESULT WINAPI D3DXTriPatchSize(const FLOAT *segments, DWORD *triangles, DWORD *vertices)
{
	if (!segments || !triangles || !vertices)
		return D3DERR_INVALIDCALL;
	const UINT side = (UINT)ceil(MAX(segments[0], MAX(segments[1], segments[2])));
	*triangles = side * side;
	*vertices = (side + 1) * (side + 2) / 2;
	return D3D_OK;
}
