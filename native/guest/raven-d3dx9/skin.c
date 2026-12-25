/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Which bones move each vertex of a mesh, and meshes whose vertices say so themselves. */
#include "mesh.h"

/* A vertex and a palette entry have room for four bones. */
enum { BLENDED = 4 };

typedef struct {
	char *name;
	D3DXMATRIX offset;
	DWORD count, *vertices;
	float *weights;
} bone;

typedef struct {
	ID3DXSkinInfo ID3DXSkinInfo_iface;
	LONG references;
	DWORD vertices, bone_count, fvf;
	float lowest;
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	bone *bones;
} skin;

#define SELF(iface) ((skin *)(iface))

/* What moves each vertex: the entries of vertex i are from start[i] to start[i + 1], by the number of their bone. */
typedef struct {
	DWORD *start, *bones;
	float *weights;
	DWORD most;
} influences;

static void free_influences(influences *own)
{
	FREE(own->start);
	FREE(own->bones);
	FREE(own->weights);
}

static HRESULT list_influences(const skin *self, influences *out)
{
	DWORD total = 0;
	memset(out, 0, sizeof *out);
	for (DWORD index = 0; index < self->bone_count; ++index)
		total += self->bones[index].count;
	out->start = ALLOC((self->vertices + 2) * sizeof *out->start);
	out->bones = ALLOC(MAX(total, 1) * sizeof *out->bones);
	out->weights = ALLOC(MAX(total, 1) * sizeof *out->weights);
	if (!out->start || !out->bones || !out->weights) {
		free_influences(out);
		return E_OUTOFMEMORY;
	}
	/* While they are filled each start lies one entry further on, and ends where the next one begins. */
	DWORD *const at = out->start + 1;
	for (UINT pass = 0; pass < 2; ++pass) {
		for (DWORD index = 0; index < self->bone_count; ++index) {
			const bone *const own = &self->bones[index];
			for (DWORD entry = 0; entry < own->count; ++entry) {
				const DWORD vertex = own->vertices[entry];
				if (vertex >= self->vertices || !own->weights[entry] || own->weights[entry] < self->lowest)
					continue;
				if (!pass) {
					++at[vertex];
					continue;
				}
				out->bones[at[vertex]] = index;
				out->weights[at[vertex]++] = own->weights[entry];
			}
		}
		for (DWORD vertex = 0, before = 0; !pass && vertex < self->vertices; ++vertex) {
			const DWORD count = at[vertex];
			out->most = MAX(out->most, count);
			at[vertex] = before;
			before += count;
		}
	}
	return S_OK;
}

/* ---- the object ---- */

static void free_bone(bone *own)
{
	FREE(own->name);
	FREE(own->vertices);
	FREE(own->weights);
}

static ULONG WINAPI skin_add(ID3DXSkinInfo *iface)
{
	return InterlockedIncrement(&SELF(iface)->references);
}

static HRESULT WINAPI skin_query(ID3DXSkinInfo *iface, REFIID riid, void **out)
{
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ID3DXSkinInfo) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	skin_add(iface);
	return S_OK;
}

static ULONG WINAPI skin_release(ID3DXSkinInfo *iface)
{
	skin *const self = SELF(iface);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		for (DWORD index = 0; index < self->bone_count; ++index)
			free_bone(&self->bones[index]);
		FREE(self->bones);
		FREE(self);
	}
	return left;
}

static bone *bone_of(ID3DXSkinInfo *iface, DWORD index)
{
	return index < SELF(iface)->bone_count ? &SELF(iface)->bones[index] : NULL;
}

static HRESULT WINAPI skin_set_influence(ID3DXSkinInfo *iface, DWORD index, DWORD count, const DWORD *vertices, const FLOAT *weights)
{
	bone *const own = bone_of(iface, index);
	if (!own || (count && (!vertices || !weights)))
		return D3DERR_INVALIDCALL;
	DWORD *const new_vertices = count ? ALLOC(count * sizeof *vertices) : NULL;
	float *const new_weights = count ? ALLOC(count * sizeof *weights) : NULL;
	if (count && (!new_vertices || !new_weights)) {
		FREE(new_vertices);
		FREE(new_weights);
		return E_OUTOFMEMORY;
	}
	if (count) {
		memcpy(new_vertices, vertices, count * sizeof *vertices);
		memcpy(new_weights, weights, count * sizeof *weights);
	}
	FREE(own->vertices);
	FREE(own->weights);
	own->vertices = new_vertices;
	own->weights = new_weights;
	own->count = count;
	return D3D_OK;
}

static HRESULT WINAPI skin_set_vertex_influence(ID3DXSkinInfo *iface, DWORD index, DWORD entry, float weight)
{
	bone *const own = bone_of(iface, index);
	if (!own || entry >= own->count)
		return D3DERR_INVALIDCALL;
	own->weights[entry] = weight;
	return D3D_OK;
}

static DWORD WINAPI skin_influence_count(ID3DXSkinInfo *iface, DWORD index)
{
	const bone *const own = bone_of(iface, index);
	return own ? own->count : 0;
}

static HRESULT WINAPI skin_influence(ID3DXSkinInfo *iface, DWORD index, DWORD *vertices, FLOAT *weights)
{
	const bone *const own = bone_of(iface, index);
	if (!own || !vertices)
		return D3DERR_INVALIDCALL;
	memcpy(vertices, own->vertices, own->count * sizeof *vertices);
	if (weights)
		memcpy(weights, own->weights, own->count * sizeof *weights);
	return D3D_OK;
}

static HRESULT WINAPI skin_vertex_influence(ID3DXSkinInfo *iface, DWORD index, DWORD entry, float *weight, DWORD *vertex)
{
	const bone *const own = bone_of(iface, index);
	if (!own || entry >= own->count)
		return D3DERR_INVALIDCALL;
	if (weight)
		*weight = own->weights[entry];
	if (vertex)
		*vertex = own->vertices[entry];
	return D3D_OK;
}

static HRESULT WINAPI skin_most_for_vertex(ID3DXSkinInfo *iface, DWORD *out)
{
	influences all;
	if (!out)
		return D3DERR_INVALIDCALL;
	const HRESULT result = list_influences(SELF(iface), &all);
	if (FAILED(result))
		return result;
	*out = all.most;
	free_influences(&all);
	return D3D_OK;
}

static DWORD WINAPI skin_bones(ID3DXSkinInfo *iface)
{
	return SELF(iface)->bone_count;
}

static HRESULT WINAPI skin_find_influence(ID3DXSkinInfo *iface, DWORD index, DWORD vertex, DWORD *entry)
{
	const bone *const own = bone_of(iface, index);
	if (!own || !entry)
		return D3DERR_INVALIDCALL;
	for (DWORD at = 0; at < own->count; ++at)
		if (own->vertices[at] == vertex) {
			*entry = at;
			return D3D_OK;
		}
	return D3DERR_NOTFOUND;
}

/* The bones of a face, each once, with the weight they have on it. A face of three vertices has at most what they have. */
static DWORD face_bones(const influences *all, const DWORD corners[3], DWORD *bones, float *weights)
{
	DWORD count = 0;
	for (UINT corner = 0; corner < 3; ++corner)
		for (DWORD entry = all->start[corners[corner]]; entry < all->start[corners[corner] + 1]; ++entry) {
			DWORD at = 0;
			while (at < count && bones[at] != all->bones[entry])
				++at;
			if (at == count) {
				bones[count] = all->bones[entry];
				weights[count++] = 0;
			}
			weights[at] += all->weights[entry];
		}
	return count;
}

/* The heaviest bones first, as many as are wanted. */
static DWORD keep_heaviest(DWORD *bones, float *weights, DWORD count, DWORD most)
{
	const DWORD kept = MIN(count, most);
	for (DWORD first = 0; count > most && first < kept; ++first) {
		DWORD best = first;
		for (DWORD at = first + 1; at < count; ++at)
			if (weights[at] > weights[best])
				best = at;
		const DWORD own = bones[best];
		const float weight = weights[best];
		bones[best] = bones[first];
		weights[best] = weights[first];
		bones[first] = own;
		weights[first] = weight;
	}
	return kept;
}

static HRESULT WINAPI skin_most_for_face(ID3DXSkinInfo *iface, IDirect3DIndexBuffer9 *indices, DWORD faces, DWORD *out)
{
	const skin *const self = SELF(iface);
	D3DINDEXBUFFER_DESC shape;
	influences all;
	void *data;
	DWORD most = 0;
	if (!indices || !out)
		return D3DERR_INVALIDCALL;
	HRESULT result = IDirect3DIndexBuffer9_GetDesc(indices, &shape);
	if (FAILED(result) || FAILED(result = list_influences(self, &all)))
		return result;
	DWORD *const bones = ALLOC(MAX(all.most, 1) * 3 * sizeof *bones);
	float *const weights = ALLOC(MAX(all.most, 1) * 3 * sizeof *weights);
	result = bones && weights ? IDirect3DIndexBuffer9_Lock(indices, 0, 0, &data, D3DLOCK_READONLY) : E_OUTOFMEMORY;
	if (SUCCEEDED(result)) {
		faces = MIN(faces, shape.Size / (shape.Format == D3DFMT_INDEX32 ? 12 : 6));
		for (DWORD face = 0; face < faces; ++face) {
			DWORD corners[3];
			for (UINT corner = 0; corner < 3; ++corner)
				corners[corner] = shape.Format == D3DFMT_INDEX32 ? ((const DWORD *)data)[face * 3 + corner] : ((const WORD *)data)[face * 3 + corner];
			if (corners[0] < self->vertices && corners[1] < self->vertices && corners[2] < self->vertices)
				most = MAX(most, face_bones(&all, corners, bones, weights));
		}
		result = IDirect3DIndexBuffer9_Unlock(indices);
		*out = most;
	}
	FREE(bones);
	FREE(weights);
	free_influences(&all);
	return result;
}

static HRESULT WINAPI skin_set_lowest(ID3DXSkinInfo *iface, FLOAT weight)
{
	SELF(iface)->lowest = weight;
	return D3D_OK;
}

static FLOAT WINAPI skin_lowest(ID3DXSkinInfo *iface)
{
	return SELF(iface)->lowest;
}

static HRESULT WINAPI skin_set_name(ID3DXSkinInfo *iface, DWORD index, const char *name)
{
	bone *const own = bone_of(iface, index);
	if (!own || !name)
		return D3DERR_INVALIDCALL;
	char *const copy = copy_text(name);
	if (!copy)
		return E_OUTOFMEMORY;
	FREE(own->name);
	own->name = copy;
	return D3D_OK;
}

static const char *WINAPI skin_name(ID3DXSkinInfo *iface, DWORD index)
{
	const bone *const own = bone_of(iface, index);
	return own ? own->name : NULL;
}

static HRESULT WINAPI skin_set_offset(ID3DXSkinInfo *iface, DWORD index, const D3DXMATRIX *matrix)
{
	bone *const own = bone_of(iface, index);
	if (!own || !matrix)
		return D3DERR_INVALIDCALL;
	own->offset = *matrix;
	return D3D_OK;
}

static D3DXMATRIX *WINAPI skin_offset(ID3DXSkinInfo *iface, DWORD index)
{
	bone *const own = bone_of(iface, index);
	return own ? &own->offset : NULL;
}
