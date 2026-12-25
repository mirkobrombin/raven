/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Vertices: their sizes, the buffers programs keep them in, and the work of matrices and lights where the program wants the result. */
#include "direct3d.h"

/* Direct3D 7 gives each set of coordinates of a texture two bits: how many numbers it has. */
static int coordinates(DWORD format, int set)
{
	static const BYTE counts[] = {2, 3, 4, 1};
	return counts[format >> (16 + set * 2) & 3];
}
static int place_size(DWORD format)
{
	static const BYTE sizes[] = {0, 12, 16, 16, 20, 24, 28, 32};
	return sizes[(format & D3DFVF_POSITION_MASK) >> 1];
}
static int sets_of(DWORD format) { return min((format & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT, 8U); }

/* Where the parts of a vertex lie, or -1. */
typedef struct {
	int normal, diffuse, specular, coordinates, size;
} parts;

static parts parts_of(DWORD format)
{
	parts out = {-1, -1, -1, -1, place_size(format)};
	if (format & D3DFVF_NORMAL)
		out.normal = out.size, out.size += 12;
	if (format & D3DFVF_RESERVED1)
		out.size += 4;
	if (format & D3DFVF_DIFFUSE)
		out.diffuse = out.size, out.size += 4;
	if (format & D3DFVF_SPECULAR)
		out.specular = out.size, out.size += 4;
	for (int set = 0; set < sets_of(format); ++set) {
		if (!set)
			out.coordinates = out.size;
		out.size += coordinates(format, set) * 4;
	}
	return out;
}
DWORD vertex_size(DWORD format) { return parts_of(format).size; }

/* ---- drawing ---- */

HRESULT draw_vertices(device *self, DWORD kind, DWORD format, const void *vertices, DWORD count, const WORD *indices, DWORD index_count, BOOL lit)
{
	if (!vertices || !vertex_size(format) || kind < D3DPT_POINTLIST || kind > D3DPT_TRIANGLEFAN)
		return DDERR_INVALIDPARAMS;
	if (!count)
		return D3D_OK;
	if (self->target->emptied || self->target->lost)
		return DDERR_SURFACELOST;
	if ((format & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW || !(format & D3DFVF_NORMAL && self->version != DEVICE_7))
		lit = lit && self->version == DEVICE_7;
	if (!use_device(self, lit))
		return DDERR_GENERIC;
	const HRESULT status = card_draw(self->owner->card, kind, format, vertices, vertex_size(format), count, indices, index_count);
	drawn(self->target);
	return status;
}

/* Puts together vertices whose parts lie in arrays of their own. */
void *gather_vertices(DWORD format, const D3DDRAWPRIMITIVESTRIDEDDATA *from, DWORD count)
{
	const parts at = parts_of(format);
	BYTE *const out = grab((SIZE_T)count * at.size + 1);
	if (!out)
		return NULL;
	for (DWORD index = 0; index < count; ++index) {
		BYTE *const to = out + index * at.size;
		memcpy(to, (const BYTE *)from->position.lpvData + index * from->position.dwStride, place_size(format));
		if (at.normal >= 0)
			memcpy(to + at.normal, (const BYTE *)from->normal.lpvData + index * from->normal.dwStride, 12);
		if (at.diffuse >= 0)
			memcpy(to + at.diffuse, (const BYTE *)from->diffuse.lpvData + index * from->diffuse.dwStride, 4);
		if (at.specular >= 0)
			memcpy(to + at.specular, (const BYTE *)from->specular.lpvData + index * from->specular.dwStride, 4);
		int place = at.coordinates;
		for (int set = 0; set < sets_of(format); ++set) {
			const int size = coordinates(format, set) * 4;
			memcpy(to + place, (const BYTE *)from->textureCoords[set].lpvData + index * from->textureCoords[set].dwStride, size);
			place += size;
		}
	}
	return out;
}

/* ---- matrices and lights ---- */

typedef struct { float x, y, z; } vector;
