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

static HRESULT read_places(loading *own, ID3DXFileData *of)
{
	x_values *const values = open_kept(own, of);
	if (!values)
		return D3DXFERR_BADOBJECT;
	own->vertices = take_dword(values);
	own->places = take_block(values, own->vertices, sizeof *own->places);
	own->faces = take_dword(values);
	if (values->short_of || !own->vertices || !own->faces)
		return D3DXERR_LOADEDMESHASNODATA;
	const HRESULT result = read_faces(values, own->faces, own->vertices, NULL, 0, &own->indices, &own->face_of);
	if (FAILED(result))
		return result;
	/* The last triangle's face says how many there are. */
	const x_values again = own->open[0];
	x_values count = {again.of, (const BYTE *)(own->places + own->vertices) + 4, again.end, FALSE};
	for (DWORD face = 0; face < own->faces; ++face) {
		const DWORD size = take_dword(&count);
		take_block(&count, size, sizeof(DWORD));
		own->triangles += size > 2 ? size - 2 : 0;
	}
	own->attributes = ALLOC(MAX(own->triangles, 1) * sizeof *own->attributes);
	return !own->attributes ? E_OUTOFMEMORY : own->triangles ? D3D_OK : D3DXERR_LOADEDMESHASNODATA;
}

static HRESULT read_normals(loading *own, ID3DXFileData *of)
{
	x_values *const values = open_kept(own, of);
	if (!values || own->normals)
		return D3DXFERR_BADOBJECT;
	own->normal_count = take_dword(values);
	own->normals = take_block(values, own->normal_count, sizeof *own->normals);
	const DWORD faces = take_dword(values);
	if (values->short_of || faces != own->faces)
		return D3DXFERR_BADVALUE;
	return read_faces(values, faces, own->normal_count, NULL, own->triangles, &own->normal_of, NULL);
}

/* A kind of values given twice counts once. */
static void add_column(loading *own, BYTE type, BYTE usage, BYTE index, const void *data, UINT stride)
{
	for (UINT at = 0; at < own->column_count; ++at)
		if (own->columns[at].element.Usage == usage && own->columns[at].element.UsageIndex == index)
			return;
	if (own->column_count < MAX_FVF_DECL_SIZE - 3)
		own->columns[own->column_count++] = (column){{0, 0, type, D3DDECLMETHOD_DEFAULT, usage, index}, data, stride};
}

static HRESULT read_texture(loading *own, ID3DXFileData *of)
{
	x_values *const values = open_kept(own, of);
	if (!values)
		return D3DXFERR_BADOBJECT;
	const DWORD count = take_dword(values);
	const void *const data = take_block(values, count, sizeof(D3DXVECTOR2));
	if (!data || count != own->vertices)
		return D3DXFERR_BADVALUE;
	add_column(own, D3DDECLTYPE_FLOAT2, D3DDECLUSAGE_TEXCOORD, 0, data, sizeof(D3DXVECTOR2));
	return D3D_OK;
}

static HRESULT read_colors(loading *own, ID3DXFileData *of)
{
	x_values values;
	if (own->colors || FAILED(open_values(of, &values)))
		return D3DXFERR_BADOBJECT;
	const DWORD count = take_dword(&values);
	own->colors = ALLOC(own->vertices * sizeof *own->colors);
	for (DWORD vertex = 0; own->colors && vertex < own->vertices; ++vertex)
		own->colors[vertex] = 0xffffffff;
	for (DWORD entry = 0; own->colors && entry < count && !values.short_of; ++entry) {
		const DWORD vertex = take_dword(&values);
		const D3DXVECTOR4 *const color = take_block(&values, 1, sizeof *color);
		if (color && vertex < own->vertices)
			write_element(&own->colors[vertex], D3DDECLTYPE_D3DCOLOR, color);
	}
	const BOOL fine = !values.short_of;
	close_values(&values);
	if (!own->colors)
		return E_OUTOFMEMORY;
	add_column(own, D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 0, own->colors, sizeof *own->colors);
	return fine ? D3D_OK : D3DXFERR_BADVALUE;
}
