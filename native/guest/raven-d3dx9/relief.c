/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What is worked out from whole images: the slopes of a height map, and the light a cube of images sends in. The helper libraries of Direct3D
 * 10 and 11 share it. */
#include "d3dx.h"

/* The slopes of a height map as directions, with how open each place lies in alpha. The picture made holds floats, whose bits the caller frees. */
HRESULT make_normals(const picture *from, DWORD flags, DWORD channel, float amplitude, const pixel_format *target, picture *made)
{
	const UINT width = from->width, height = from->height;
	D3DXVECTOR4 *const values = ALLOC((size_t)width * height * sizeof *values), *const row = ALLOC(width * sizeof *row);
	float *const heights = ALLOC((size_t)width * height * sizeof *heights);
	const picture none = {NULL};
	*made = none;
	if (!values || !row || !heights) {
		FREE(values);
		FREE(row);
		FREE(heights);
		return E_OUTOFMEMORY;
	}
	for (UINT y = 0; y < height; ++y) {
		read_pixels(from, y, 0, row);
		for (UINT x = 0; x < width; ++x)
			heights[(size_t)y * width + x] = channel == D3DX_CHANNEL_RED ? row[x].x : channel == D3DX_CHANNEL_GREEN ? row[x].y :
				channel == D3DX_CHANNEL_BLUE ? row[x].z : channel == D3DX_CHANNEL_ALPHA ? row[x].w :
				0.2125f * row[x].x + 0.7154f * row[x].y + 0.0721f * row[x].z;
	}
	const BOOL encoded = !target->is_signed && target->kind != PIXEL_FLOAT && target->kind != PIXEL_HALF;
	const BOOL mirror_u = flags & D3DX_NORMALMAP_MIRROR_U, mirror_v = flags & D3DX_NORMALMAP_MIRROR_V;
	const float sign = flags & D3DX_NORMALMAP_INVERTSIGN ? -1 : 1;
	for (UINT y = 0; y < height; ++y)
		for (UINT x = 0; x < width; ++x) {
			const UINT columns[3] = {x ? x - 1 : mirror_u ? 0 : width - 1, x, x + 1 < width ? x + 1 : mirror_u ? x : 0};
			const UINT rows[3] = {y ? y - 1 : mirror_v ? 0 : height - 1, y, y + 1 < height ? y + 1 : mirror_v ? y : 0};
			D3DXVECTOR3 normal = {0, 0, 1};
			float blocked = 0;
			for (int v = 0; v < 3; ++v)
				for (int u = 0; u < 3; ++u) {
					const float at = heights[(size_t)rows[v] * width + columns[u]];
					normal.x += (1 - u) * at * amplitude / 6;
					normal.y += (1 - v) * at * amplitude / 6;
					blocked += MAX((at - heights[(size_t)y * width + x]) * amplitude, 0.0f) / 8;
				}
			D3DXVec3Normalize(&normal, &normal);
			D3DXVec3Scale(&normal, &normal, sign);
			D3DXVECTOR4 *const value = values + (size_t)y * width + x;
			value->x = encoded ? normal.x / 2 + 0.5f : normal.x;
			value->y = encoded ? normal.y / 2 + 0.5f : normal.y;
			value->z = encoded ? normal.z / 2 + 0.5f : normal.z;
			value->w = flags & D3DX_NORMALMAP_COMPUTE_OCCLUSION ? MAX(1 - blocked, 0.0f) : 1;
		}
	const picture whole = {format_of(D3DFMT_A32B32G32R32F), (BYTE *)values, width * sizeof *values, 0, 0, 0, 0, width, height, 1, width, height, NULL};
	*made = whole;
	FREE(row);
	FREE(heights);
	return S_OK;
}

/* Where a place on a face of a cube lies, seen from the middle. */
void face_direction(UINT face, float u, float v, D3DXVECTOR3 *out)
{
	const D3DXVECTOR3 directions[6] = {{1, -v, -u}, {-1, -v, u}, {u, 1, v}, {u, -1, -v}, {u, -v, 1}, {-u, -v, -1}};
	*out = directions[face];
}

/* The light a cube of images sends in, each texel weighed by how much of the sphere it covers. */
HRESULT project_cube(UINT order, const picture faces[6], float *red, float *green, float *blue)
{
	double sums[3][SH_VALUES] = {{0}}, whole = 0;
	for (UINT face = 0; face < 6; ++face) {
		const picture *const from = &faces[face];
		D3DXVECTOR4 *const row = ALLOC(from->width * sizeof *row);
		if (!row)
			return E_OUTOFMEMORY;
		for (UINT y = 0; y < from->height; ++y) {
			read_pixels(from, y, 0, row);
			for (UINT x = 0; x < from->width; ++x) {
				D3DXVECTOR3 direction;
				float basis[SH_VALUES];
				face_direction(face, (2 * x + 1.0f) / from->width - 1, (2 * y + 1.0f) / from->height - 1, &direction);
				const float square = direction.x * direction.x + direction.y * direction.y + direction.z * direction.z, weight = 1 / (square * root(square));
				D3DXVec3Normalize(&direction, &direction);
				D3DXSHEvalDirection(basis, order, &direction);
				whole += weight;
				for (UINT index = 0; index < order * order; ++index) {
					sums[0][index] += (double)row[x].x * weight * basis[index];
					sums[1][index] += (double)row[x].y * weight * basis[index];
					sums[2][index] += (double)row[x].z * weight * basis[index];
				}
			}
		}
		FREE(row);
	}
	float *const channels[3] = {red, green, blue};
	for (int channel = 0; channel < 3; ++channel)
		for (UINT index = 0; channels[channel] && index < order * order; ++index)
			channels[channel][index] = (float)(sums[channel][index] * 4 * 3.14159265358979323846 / whole);
	return S_OK;
}
