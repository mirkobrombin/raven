/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Meshes out of files: their vertices with all that describes them, materials, effects and bones. */
#include "xof.h"

/* Values that each vertex of the file has. */
typedef struct {
	D3DVERTEXELEMENT9 element;
	const BYTE *data;
	UINT stride;
} column;

typedef struct {
	/* The values below point into these objects, which stay open until the mesh is made. */
	x_values open[8];
	UINT open_count;
	DWORD vertices, faces, triangles;
	const D3DXVECTOR3 *places;
	DWORD *indices, *face_of;   /* three for each triangle, and the face of the file it is part of */
	column columns[MAX_FVF_DECL_SIZE];
	UINT column_count;
	D3DCOLOR *colors;
	const D3DXVECTOR3 *normals;
	DWORD normal_count;
	DWORD *normal_of;           /* of each corner of each triangle */
	DWORD *attributes;          /* of each triangle */
	DWORD *origins, *origin_normals, new_vertices;
	const DWORD *points;        /* which vertex each is a copy of, when the file says so */
	const DWORD *adjacency;
} loading;

static void end_loading(loading *own)
{
	while (own->open_count)
		close_values(&own->open[--own->open_count]);
	FREE(own->indices);
	FREE(own->face_of);
	FREE(own->colors);
	FREE(own->normal_of);
	FREE(own->attributes);
	FREE(own->origins);
	FREE(own->origin_normals);
}

static x_values *open_kept(loading *own, ID3DXFileData *of)
{
	if (own->open_count == COUNT(own->open) || FAILED(open_values(of, &own->open[own->open_count])))
		return NULL;
	return &own->open[own->open_count++];
}

/* Faces of the file as triangles, each corner's index checked. With `corners` each face has to have as many as the mesh's own. */
static HRESULT read_faces(x_values *values, DWORD faces, DWORD limit, const DWORD *corners, DWORD triangles, DWORD **indices, DWORD **face_of)
{
	const x_values start = *values;
	DWORD count = 0;
	for (DWORD face = 0; face < faces; ++face) {
		const DWORD size = take_dword(values);
		if (!take_block(values, size, sizeof(DWORD)) || (corners && size != corners[face]))
			return D3DXFERR_BADVALUE;
		count += size > 2 ? size - 2 : 0;
	}
	if (triangles && count != triangles)
		return D3DXFERR_BADVALUE;
	*indices = ALLOC(MAX(count, 1) * 3 * sizeof **indices);
	if (face_of)
		*face_of = ALLOC((count + 1) * sizeof **face_of);
	if (!*indices || (face_of && !*face_of))
		return E_OUTOFMEMORY;
	*values = start;
	for (DWORD face = 0, triangle = 0; face < faces; ++face) {
		const DWORD size = take_dword(values);
		const DWORD *const from = take_block(values, size, sizeof *from);
		for (DWORD corner = 0; corner < size; ++corner)
			if (from[corner] >= limit)
				return D3DXFERR_BADVALUE;
		for (DWORD corner = 2; corner < size; ++corner, ++triangle) {
			const DWORD three[] = {from[0], from[corner - 1], from[corner]};
			memcpy(&(*indices)[triangle * 3], three, sizeof three);
			if (face_of)
				(*face_of)[triangle] = face;
		}
	}
	return values->short_of ? D3DXFERR_BADVALUE : D3D_OK;
}
