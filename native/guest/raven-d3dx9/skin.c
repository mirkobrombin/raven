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

static HRESULT WINAPI skin_clone(ID3DXSkinInfo *iface, ID3DXSkinInfo **out)
{
	const skin *const self = SELF(iface);
	if (!out)
		return D3DERR_INVALIDCALL;
	HRESULT result = D3DXCreateSkinInfo(self->vertices, self->declaration, self->bone_count, out);
	for (DWORD index = 0; SUCCEEDED(result) && index < self->bone_count; ++index) {
		const bone *const own = &self->bones[index];
		result = skin_set_influence(*out, index, own->count, own->vertices, own->weights);
		if (SUCCEEDED(result) && own->name)
			result = skin_set_name(*out, index, own->name);
		if (SUCCEEDED(result))
			result = skin_set_offset(*out, index, &own->offset);
		if (FAILED(result)) {
			skin_release(*out);
			*out = NULL;
		}
	}
	if (SUCCEEDED(result))
		SELF(*out)->lowest = self->lowest;
	return result;
}

/* `remap` has for each new vertex the old one it is, so an old one may have become more. */
static HRESULT WINAPI skin_remap(ID3DXSkinInfo *iface, DWORD vertices, DWORD *remap)
{
	skin *const self = SELF(iface);
	if (!remap)
		return D3DERR_INVALIDCALL;
	float *const by_vertex = ALLOC(MAX(self->vertices, 1) * sizeof *by_vertex);
	HRESULT result = by_vertex ? D3D_OK : E_OUTOFMEMORY;
	for (DWORD index = 0; SUCCEEDED(result) && index < self->bone_count; ++index) {
		bone *const own = &self->bones[index];
		DWORD count = 0;
		memset(by_vertex, 0, self->vertices * sizeof *by_vertex);
		for (DWORD entry = 0; entry < own->count; ++entry)
			if (own->vertices[entry] < self->vertices)
				by_vertex[own->vertices[entry]] = own->weights[entry];
		for (DWORD vertex = 0; vertex < vertices; ++vertex)
			count += remap[vertex] < self->vertices && by_vertex[remap[vertex]];
		DWORD *const new_vertices = ALLOC(MAX(count, 1) * sizeof *new_vertices);
		float *const new_weights = ALLOC(MAX(count, 1) * sizeof *new_weights);
		if (new_vertices && new_weights) {
			count = 0;
			for (DWORD vertex = 0; vertex < vertices; ++vertex)
				if (remap[vertex] < self->vertices && by_vertex[remap[vertex]]) {
					new_vertices[count] = vertex;
					new_weights[count++] = by_vertex[remap[vertex]];
				}
			result = skin_set_influence(iface, index, count, new_vertices, new_weights);
		} else {
			result = E_OUTOFMEMORY;
		}
		FREE(new_vertices);
		FREE(new_weights);
	}
	FREE(by_vertex);
	if (SUCCEEDED(result))
		self->vertices = vertices;
	return result;
}

static HRESULT WINAPI skin_set_declaration(ID3DXSkinInfo *iface, const D3DVERTEXELEMENT9 *declaration)
{
	skin *const self = SELF(iface);
	if (!declaration)
		return D3DERR_INVALIDCALL;
	const UINT count = D3DXGetDeclLength(declaration);
	if (count >= MAX_FVF_DECL_SIZE)
		return D3DERR_INVALIDCALL;
	memmove(self->declaration, declaration, (count + 1) * sizeof *declaration);
	if (FAILED(D3DXFVFFromDeclarator(self->declaration, &self->fvf)))
		self->fvf = 0;
	return D3D_OK;
}

static HRESULT WINAPI skin_set_fvf(ID3DXSkinInfo *iface, DWORD fvf)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	const HRESULT result = D3DXDeclaratorFromFVF(fvf, declaration);
	return FAILED(result) ? result : skin_set_declaration(iface, declaration);
}

static DWORD WINAPI skin_fvf(ID3DXSkinInfo *iface)
{
	return SELF(iface)->fvf;
}

static HRESULT WINAPI skin_declaration(ID3DXSkinInfo *iface, D3DVERTEXELEMENT9 out[MAX_FVF_DECL_SIZE])
{
	const skin *const self = SELF(iface);
	if (!out)
		return D3DERR_INVALIDCALL;
	memcpy(out, self->declaration, (D3DXGetDeclLength(self->declaration) + 1) * sizeof *out);
	return D3D_OK;
}

/* ---- moving vertices ---- */

static HRESULT WINAPI skin_update(ID3DXSkinInfo *iface, const D3DXMATRIX *bones, const D3DXMATRIX *turned, const void *from, void *to)
{
	const skin *const self = SELF(iface);
	const UINT size = D3DXGetDeclVertexSize(self->declaration, 0);
	influences all;
	if (!bones || !from || !to || !size)
		return D3DERR_INVALIDCALL;
	const HRESULT result = list_influences(self, &all);
	if (FAILED(result))
		return result;
	for (DWORD vertex = 0; vertex < self->vertices; ++vertex) {
		const BYTE *const old = (const BYTE *)from + (size_t)vertex * size;
		BYTE *const new = (BYTE *)to + (size_t)vertex * size;
		const DWORD first = all.start[vertex], end = all.start[vertex + 1];
		memmove(new, old, size);
		for (const D3DVERTEXELEMENT9 *own = self->declaration; first < end && own->Stream != 0xff; ++own) {
			const BOOL place = own->Usage == D3DDECLUSAGE_POSITION && !own->UsageIndex;
			const BOOL normal = own->Usage == D3DDECLUSAGE_NORMAL, along = own->Usage == D3DDECLUSAGE_TANGENT || own->Usage == D3DDECLUSAGE_BINORMAL;
			D3DXVECTOR3 total = {0, 0, 0};
			D3DXVECTOR4 value;
			if (!place && !normal && !along)
				continue;
			/* The new vertex still has the old one's values, also when it lies in the same place. */
			read_element(new + own->Offset, own->Type, &value);
			const D3DXVECTOR3 start = {value.x, value.y, value.z};
			for (DWORD entry = first; entry < end; ++entry) {
				const D3DXMATRIX *const by = &(normal && turned ? turned : bones)[all.bones[entry]];
				D3DXVECTOR3 moved;
				if (place)
					D3DXVec3TransformCoord(&moved, &start, by);
				else
					D3DXVec3TransformNormal(&moved, &start, by);
				D3DXVec3Add(&total, &total, D3DXVec3Scale(&moved, &moved, all.weights[entry]));
			}
			if (!place)
				D3DXVec3Normalize(&total, &total);
			value = (D3DXVECTOR4){total.x, total.y, total.z, value.w};
			write_element(new + own->Offset, own->Type, &value);
		}
	}
	free_influences(&all);
	return D3D_OK;
}

/* ---- meshes whose vertices have the weights ---- */

/* Faces of one subset that one set of bones moves. */
typedef struct {
	DWORD attribute, count, faces;
	DWORD *bones;
} bone_group;

typedef struct {
	influences all;
	DWORD faces, vertices, group_count, room, most;
	DWORD *indices, *attributes, *group_of, *order;
	DWORD *new_indices, *origins, *origin_groups, new_vertices;
	bone_group *groups;
} blend_work;

static void end_blend(blend_work *own)
{
	free_influences(&own->all);
	for (DWORD index = 0; index < own->group_count; ++index)
		FREE(own->groups[index].bones);
	FREE(own->indices);
	FREE(own->attributes);
	FREE(own->group_of);
	FREE(own->order);
	FREE(own->new_indices);
	FREE(own->origins);
	FREE(own->origin_groups);
	FREE(own->groups);
}

static DWORD missing_bones(const bone_group *group, const DWORD *bones, DWORD count)
{
	DWORD missing = 0;
	for (DWORD index = 0; index < count; ++index) {
		DWORD at = 0;
		while (at < group->count && group->bones[at] != bones[index])
			++at;
		missing += at == group->count;
	}
	return missing;
}

/* Puts each face in the group that needs the fewest more bones for it, or in a new one. The faces with the most bones go first. */
static HRESULT group_faces(blend_work *own, BOOL indexed)
{
	const DWORD widest = MAX(own->all.most, 1) * 3;
	DWORD *const bones = ALLOC(widest * sizeof *bones), held = 0;
	float *const weights = ALLOC(widest * sizeof *weights);
	HRESULT result = bones && weights ? D3D_OK : E_OUTOFMEMORY;
	for (DWORD wanted = widest + 1; SUCCEEDED(result) && wanted--;)
		for (DWORD face = 0; SUCCEEDED(result) && face < own->faces; ++face) {
			DWORD count = face_bones(&own->all, &own->indices[face * 3], bones, weights), best = NOWHERE, fewest = NOWHERE;
			if (count != wanted)
				continue;
			if (!indexed)
				count = keep_heaviest(bones, weights, count, own->room);
			else if (count > own->room)
				result = D3DERR_INVALIDCALL;
			for (DWORD at = 0; SUCCEEDED(result) && fewest && at < own->group_count; ++at) {
				const bone_group *const group = &own->groups[at];
				const DWORD missing = group->attribute == own->attributes[face] ? missing_bones(group, bones, count) : NOWHERE;
				if (missing < fewest && group->count + missing <= own->room) {
					best = at;
					fewest = missing;
				}
			}
			if (SUCCEEDED(result) && best == NOWHERE) {
				if (own->group_count == held) {
					bone_group *const more = grow(own->groups, (held = MAX(held * 2, 16)) * sizeof *more);
					if (!more) {
						result = E_OUTOFMEMORY;
						break;
					}
					own->groups = more;
				}
				best = own->group_count;
				own->groups[best] = (bone_group){own->attributes[face], 0, 0, ALLOC(own->room * sizeof *bones)};
				if (!own->groups[best].bones) {
					result = E_OUTOFMEMORY;
					break;
				}
				++own->group_count;
			}
			if (FAILED(result))
				break;
			bone_group *const group = &own->groups[best];
			own->group_of[face] = best;
			++group->faces;
			for (DWORD index = 0; index < count; ++index)
				if (missing_bones(group, &bones[index], 1))
					group->bones[group->count++] = bones[index];
		}
	FREE(bones);
	FREE(weights);
	return result;
}

/* The groups of a subset follow each other, and so do the faces of a group. */
static HRESULT order_groups(blend_work *own, DWORD options)
{
	DWORD *const rank = ALLOC(own->group_count * 2 * sizeof *rank), *const start = rank + own->group_count, total = 0;
	bone_group *const sorted = ALLOC(own->group_count * sizeof *sorted);
	if (!rank || !sorted) {
		FREE(rank);
		FREE(sorted);
		return E_OUTOFMEMORY;
	}
	for (DWORD group = 0; group < own->group_count; ++group)
		for (DWORD other = 0; other < own->group_count; ++other)
			rank[group] += own->groups[other].attribute < own->groups[group].attribute ||
				(own->groups[other].attribute == own->groups[group].attribute && other < group);
	for (DWORD group = 0; group < own->group_count; ++group)
		sorted[rank[group]] = own->groups[group];
	memcpy(own->groups, sorted, own->group_count * sizeof *sorted);
	FREE(sorted);
	for (DWORD group = 0; group < own->group_count; ++group) {
		start[group] = total;
		total += own->groups[group].faces;
	}
	for (DWORD face = 0; face < own->faces; ++face) {
		own->group_of[face] = rank[own->group_of[face]];
		own->order[start[own->group_of[face]]++] = face;
	}
	FREE(rank);
	HRESULT result = D3D_OK;
	for (DWORD group = 0, first = 0; SUCCEEDED(result) && options & (D3DXMESHOPT_VERTEXCACHE | D3DXMESHOPT_STRIPREORDER) && group < own->group_count;
		first += own->groups[group++].faces) {
		const DWORD count = own->groups[group].faces;
		DWORD *const corners = ALLOC(count * 5 * sizeof *corners), *const places = corners + count * 3, *const old = places + count;
		if (!corners)
			return E_OUTOFMEMORY;
		for (DWORD face = 0; face < count; ++face)
			memcpy(&corners[face * 3], &own->indices[own->order[first + face] * 3], 3 * sizeof *corners);
		memcpy(old, &own->order[first], count * sizeof *old);
		result = order_faces(corners, count, own->vertices, places);
		for (DWORD face = 0; SUCCEEDED(result) && face < count; ++face)
			own->order[first + face] = old[places[face]];
		FREE(corners);
	}
	return result;
}

/* A vertex that faces of more groups use has a copy in each. */
static HRESULT place_vertices(blend_work *own)
{
	DWORD *const place = ALLOC(own->vertices * sizeof *place), before = NOWHERE;
	own->new_indices = ALLOC(own->faces * 3 * sizeof *own->new_indices);
	own->origins = ALLOC(own->faces * 3 * sizeof *own->origins);
	own->origin_groups = ALLOC(own->faces * 3 * sizeof *own->origin_groups);
	if (!place || !own->new_indices || !own->origins || !own->origin_groups) {
		FREE(place);
		return E_OUTOFMEMORY;
	}
	for (DWORD corner = 0; corner < own->faces * 3; ++corner) {
		const DWORD face = own->order[corner / 3], old = own->indices[face * 3 + corner % 3], group = own->group_of[face];
		if (group != before)
			memset(place, 0xff, own->vertices * sizeof *place);
		before = group;
		if (place[old] == NOWHERE) {
			own->origins[own->new_vertices] = old;
			own->origin_groups[own->new_vertices] = group;
			place[old] = own->new_vertices++;
		}
		own->new_indices[corner] = place[old];
	}
	FREE(place);
	return D3D_OK;
}

/* The mesh's declaration with weights and, when wanted, indices right after the position. */
static HRESULT blended_declaration(ID3DXMesh *mesh, DWORD most, BOOL indexed, D3DVERTEXELEMENT9 out[MAX_FVF_DECL_SIZE])
{
	static const D3DVERTEXELEMENT9 end = D3DDECL_END();
	D3DVERTEXELEMENT9 old[MAX_FVF_DECL_SIZE], *to = out;
	WORD offset = 0;
	HRESULT result = mesh->lpVtbl->GetDeclaration(mesh, old);
	if (FAILED(result))
		return result;
	if (!find_element(old, D3DDECLUSAGE_POSITION, 0) || D3DXGetDeclLength(old) + 3 > MAX_FVF_DECL_SIZE)
		return D3DERR_INVALIDCALL;
	for (const D3DVERTEXELEMENT9 *from = old; from->Stream != 0xff; ++from) {
		if (from->Usage == D3DDECLUSAGE_BLENDWEIGHT || from->Usage == D3DDECLUSAGE_BLENDINDICES)
			continue;
		*to = *from;
		to++->Offset = offset;
		offset += (WORD)element_size(from->Type);
		if (from->Usage != D3DDECLUSAGE_POSITION || from->UsageIndex)
			continue;
		if (most > 1) {
			*to++ = (D3DVERTEXELEMENT9){0, offset, (BYTE)(D3DDECLTYPE_FLOAT1 + most - 2), D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BLENDWEIGHT, 0};
			offset += (WORD)((most - 1) * sizeof(float));
		}
		if (indexed) {
			*to++ = (D3DVERTEXELEMENT9){0, offset, D3DDECLTYPE_UBYTE4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BLENDINDICES, 0};
			offset += 4;
		}
	}
	*to = end;
	return D3D_OK;
}

/* The weights of a vertex against the bones of its group: by their places there, or, with indices, one after the other. */
static void put_weights(const blend_work *own, DWORD vertex, BOOL indexed, const D3DVERTEXELEMENT9 *declaration, BYTE *to)
{
	const bone_group *const group = &own->groups[own->origin_groups[vertex]];
	const DWORD old = own->origins[vertex], first = own->all.start[old], count = own->all.start[old + 1] - first;
	const D3DVERTEXELEMENT9 *const weight_element = find_element(declaration, D3DDECLUSAGE_BLENDWEIGHT, 0);
	const D3DVERTEXELEMENT9 *const index_element = find_element(declaration, D3DDECLUSAGE_BLENDINDICES, 0);
	float weights[BLENDED] = {0}, total = 0;
	BYTE places[BLENDED] = {0};
	DWORD used = 0, taken = 0;
	for (DWORD turn = 0; turn < count && used < BLENDED; ++turn) {
		/* The heaviest that is left, whose bone the group has. */
		DWORD best = NOWHERE, place = 0;
		for (DWORD entry = 0; entry < count && entry < 32; ++entry)
			if (!(taken >> entry & 1) && (best == NOWHERE || own->all.weights[first + entry] > own->all.weights[first + best]))
				best = entry;
		if (best == NOWHERE)
			break;
		taken |= 1u << best;
		while (place < group->count && group->bones[place] != own->all.bones[first + best])
			++place;
		if (place == group->count)
			continue;
		const DWORD at = indexed ? used : place;
		weights[at] = own->all.weights[first + best];
		places[used++] = (BYTE)place;
		total += weights[at];
	}
	if (!total)
		weights[0] = total = 1;
	/* What the weights leave to one is the last bone's. */
	for (DWORD index = 0; weight_element && index + 1 < own->most; ++index)
		((float *)(to + weight_element->Offset))[index] = weights[index] / total;
	if (index_element)
		memcpy(to + index_element->Offset, places, sizeof places);
}

static HRESULT make_table(const blend_work *own, ID3DXMesh *mesh, DWORD room, ID3DXBuffer **out)
{
	const DWORD count = own->group_count;
	D3DXATTRIBUTERANGE *const ranges = ALLOC(count * sizeof *ranges);
	HRESULT result = ranges ? D3DXCreateBuffer(count * (sizeof(D3DXBONECOMBINATION) + room * sizeof(DWORD)), out) : E_OUTOFMEMORY;
	if (SUCCEEDED(result)) {
		D3DXBONECOMBINATION *const table = ID3DXBuffer_GetBufferPointer(*out);
		DWORD *bones = (DWORD *)(table + count), face = 0, vertex = 0;
		for (DWORD group = 0; group < count; ++group, bones += room) {
			const bone_group *const from = &own->groups[group];
			const DWORD first = vertex;
			while (vertex < own->new_vertices && own->origin_groups[vertex] == group)
				++vertex;
			table[group] = (D3DXBONECOMBINATION){from->attribute, face, from->faces, first, vertex - first, bones};
			ranges[group] = (D3DXATTRIBUTERANGE){group, face, from->faces, first, vertex - first};
			for (DWORD index = 0; index < room; ++index)
				bones[index] = index < from->count ? from->bones[index] : NOWHERE;
			face += from->faces;
		}
		result = mesh->lpVtbl->SetAttributeTable(mesh, ranges, count);
	}
	FREE(ranges);
	return result;
}

static HRESULT fill_blended(const blend_work *own, ID3DXMesh *in, ID3DXMesh *out, BOOL indexed, const D3DVERTEXELEMENT9 *declaration)
{
	const DWORD size = out->lpVtbl->GetNumBytesPerVertex(out);
	IDirect3DDevice9 *device;
	ID3DXMesh *copy;
	DWORD *attributes;
	BYTE *from, *to;
	HRESULT result = write_indices((ID3DXBaseMesh *)out, own->new_indices);
	if (FAILED(result) || FAILED(result = in->lpVtbl->GetDevice(in, &device)))
		return result;
	/* A copy with the new declaration has all but the weights where they go. */
	result = in->lpVtbl->CloneMesh(in, D3DXMESH_SYSTEMMEM | (in->lpVtbl->GetOptions(in) & D3DXMESH_32BIT), declaration, device, &copy);
	IDirect3DDevice9_Release(device);
	if (FAILED(result))
		return result;
	if (SUCCEEDED(result = copy->lpVtbl->LockVertexBuffer(copy, D3DLOCK_READONLY, (void **)&from))) {
		if (SUCCEEDED(result = out->lpVtbl->LockVertexBuffer(out, 0, (void **)&to))) {
			for (DWORD vertex = 0; vertex < own->new_vertices; ++vertex) {
				memcpy(to + (size_t)vertex * size, from + (size_t)own->origins[vertex] * size, size);
				put_weights(own, vertex, indexed, declaration, to + (size_t)vertex * size);
			}
			out->lpVtbl->UnlockVertexBuffer(out);
		}
		copy->lpVtbl->UnlockVertexBuffer(copy);
	}
	copy->lpVtbl->Release(copy);
	if (SUCCEEDED(result) && SUCCEEDED(result = out->lpVtbl->LockAttributeBuffer(out, 0, &attributes))) {
		for (DWORD face = 0; face < own->faces; ++face)
			attributes[face] = own->group_of[own->order[face]];
		result = out->lpVtbl->UnlockAttributeBuffer(out);
	}
	return result;
}

static HRESULT new_adjacency(const blend_work *own, const DWORD *adjacency, DWORD *out)
{
	DWORD *const place = ALLOC(own->faces * sizeof *place), *joined = NULL;
	HRESULT result = place ? D3D_OK : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && !adjacency) {
		joined = ALLOC(own->faces * 3 * sizeof *joined);
		result = joined ? join_faces(own->indices, own->faces, own->vertices, NULL, joined) : E_OUTOFMEMORY;
		adjacency = joined;
	}
	for (DWORD face = 0; SUCCEEDED(result) && face < own->faces; ++face)
		place[own->order[face]] = face;
	for (DWORD edge = 0; SUCCEEDED(result) && edge < own->faces * 3; ++edge) {
		const DWORD other = adjacency[own->order[edge / 3] * 3 + edge % 3];
		out[edge] = other < own->faces ? place[other] : NOWHERE;
	}
	FREE(place);
	FREE(joined);
	return result;
}

static HRESULT convert(const skin *self, ID3DXMesh *in, DWORD options, BOOL indexed, DWORD palette, const DWORD *adjacency_in, DWORD *adjacency_out,
	DWORD *face_remap, ID3DXBuffer **vertex_remap, DWORD *most, DWORD *combination_count, ID3DXBuffer **combinations, ID3DXMesh **out)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	blend_work own = {0};
	IDirect3DDevice9 *device;
	ID3DXMesh *made = NULL;
	ID3DXBuffer *table = NULL;
	DWORD *attributes;
	if (vertex_remap)
		*vertex_remap = NULL;
	if (!in || !out || !combination_count || !combinations || (indexed && (!palette || palette > 256)) || in->lpVtbl->GetNumVertices(in) != self->vertices)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	*combinations = NULL;
	own.faces = in->lpVtbl->GetNumFaces(in);
	own.vertices = self->vertices;
	own.indices = read_indices((ID3DXBaseMesh *)in);
	own.attributes = ALLOC(own.faces * sizeof *own.attributes);
	own.group_of = ALLOC(own.faces * sizeof *own.group_of);
	own.order = ALLOC(own.faces * sizeof *own.order);
	HRESULT result = own.indices && own.attributes && own.group_of && own.order ? list_influences(self, &own.all) : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && SUCCEEDED(result = in->lpVtbl->LockAttributeBuffer(in, D3DLOCK_READONLY, &attributes))) {
		memcpy(own.attributes, attributes, own.faces * sizeof *attributes);
		in->lpVtbl->UnlockAttributeBuffer(in);
	}
	if (SUCCEEDED(result)) {
		own.room = indexed ? palette : BLENDED;
		if (!indexed) {
			/* No group needs room for more bones than the face with the most of them. */
			DWORD *const bones = ALLOC(MAX(own.all.most, 1) * 3 * sizeof *bones), widest = 1;
			float *const weights = ALLOC(MAX(own.all.most, 1) * 3 * sizeof *weights);
			for (DWORD face = 0; bones && weights && face < own.faces; ++face)
				widest = MAX(widest, face_bones(&own.all, &own.indices[face * 3], bones, weights));
			result = bones && weights ? D3D_OK : E_OUTOFMEMORY;
			own.room = MIN(widest, BLENDED);
			FREE(bones);
			FREE(weights);
		}
		own.most = indexed ? MIN(MAX(own.all.most, 1), BLENDED) : own.room;
	}
	if (SUCCEEDED(result))
		result = group_faces(&own, indexed);
	if (SUCCEEDED(result))
		result = order_groups(&own, options);
	if (SUCCEEDED(result))
		result = place_vertices(&own);
	if (SUCCEEDED(result))
		result = blended_declaration(in, own.most, indexed, declaration);
	if (SUCCEEDED(result) && SUCCEEDED(result = in->lpVtbl->GetDevice(in, &device))) {
		const DWORD kept = (options & 0x1ffff & ~(DWORD)D3DXMESH_VB_SHARE) | (own.new_vertices > 0xffff ? D3DXMESH_32BIT : 0);
		result = D3DXCreateMesh(own.faces, own.new_vertices, kept, declaration, device, &made);
		IDirect3DDevice9_Release(device);
	}
	if (SUCCEEDED(result))
		result = fill_blended(&own, in, made, indexed, declaration);
	if (SUCCEEDED(result))
		result = make_table(&own, made, own.room, &table);
	if (SUCCEEDED(result) && adjacency_out)
		result = new_adjacency(&own, adjacency_in, adjacency_out);
	if (SUCCEEDED(result) && vertex_remap && SUCCEEDED(result = D3DXCreateBuffer(own.new_vertices * sizeof(DWORD), vertex_remap)))
		memcpy(ID3DXBuffer_GetBufferPointer(*vertex_remap), own.origins, own.new_vertices * sizeof(DWORD));
	if (SUCCEEDED(result)) {
		if (face_remap)
			memcpy(face_remap, own.order, own.faces * sizeof *face_remap);
		if (most)
			*most = own.most;
		*combination_count = own.group_count;
		*combinations = table;
		*out = made;
	} else {
		if (table)
			ID3DXBuffer_Release(table);
		if (made)
			made->lpVtbl->Release(made);
	}
	end_blend(&own);
	return result;
}

static HRESULT WINAPI skin_blended(ID3DXSkinInfo *iface, ID3DXMesh *in, DWORD options, const DWORD *adjacency_in, DWORD *adjacency_out, DWORD *face_remap,
	ID3DXBuffer **vertex_remap, DWORD *most, DWORD *count, ID3DXBuffer **combinations, ID3DXMesh **out)
{
	return convert(SELF(iface), in, options, FALSE, 0, adjacency_in, adjacency_out, face_remap, vertex_remap, most, count, combinations, out);
}

static HRESULT WINAPI skin_indexed(ID3DXSkinInfo *iface, ID3DXMesh *in, DWORD options, DWORD palette, const DWORD *adjacency_in, DWORD *adjacency_out,
	DWORD *face_remap, ID3DXBuffer **vertex_remap, DWORD *most, DWORD *count, ID3DXBuffer **combinations, ID3DXMesh **out)
{
	return convert(SELF(iface), in, options, TRUE, palette, adjacency_in, adjacency_out, face_remap, vertex_remap, most, count, combinations, out);
}

/* ---- making one ---- */

HRESULT WINAPI D3DXCreateSkinInfo(DWORD vertices, const D3DVERTEXELEMENT9 *declaration, DWORD bones, ID3DXSkinInfo **out)
{
	static ID3DXSkinInfoVtbl methods = {skin_query, skin_add, skin_release, skin_set_influence, skin_set_vertex_influence, skin_influence_count,
		skin_influence, skin_vertex_influence, skin_most_for_vertex, skin_bones, skin_find_influence, skin_most_for_face, skin_set_lowest, skin_lowest,
		skin_set_name, skin_name, skin_set_offset, skin_offset, skin_clone, skin_remap, skin_set_fvf, skin_set_declaration, skin_fvf, skin_declaration,
		skin_update, skin_blended, skin_indexed};
	if (!declaration || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	skin *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DXSkinInfo_iface.lpVtbl = &methods;
	self->references = 1;
	self->vertices = vertices;
	self->bone_count = bones;
	self->bones = ALLOC(MAX(bones, 1) * sizeof *self->bones);
	const HRESULT result = self->bones ? skin_set_declaration(&self->ID3DXSkinInfo_iface, declaration) : E_OUTOFMEMORY;
	if (FAILED(result)) {
		FREE(self->bones);
		FREE(self);
		return result;
	}
	for (DWORD index = 0; index < bones; ++index)
		D3DXMatrixIdentity(&self->bones[index].offset);
	*out = &self->ID3DXSkinInfo_iface;
	return D3D_OK;
}

HRESULT WINAPI D3DXCreateSkinInfoFVF(DWORD vertices, DWORD fvf, DWORD bones, ID3DXSkinInfo **out)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	const HRESULT result = D3DXDeclaratorFromFVF(fvf, declaration);
	return FAILED(result) ? result : D3DXCreateSkinInfo(vertices, declaration, bones, out);
}

HRESULT WINAPI D3DXCreateSkinInfoFromBlendedMesh(ID3DXBaseMesh *mesh, DWORD bones, const D3DXBONECOMBINATION *table, ID3DXSkinInfo **out)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	DWORD groups = 0;
	BYTE *data;
	if (!mesh || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	HRESULT result = mesh->lpVtbl->GetDeclaration(mesh, declaration);
	if (FAILED(result))
		return result;
	const D3DVERTEXELEMENT9 *const weights = find_element(declaration, D3DDECLUSAGE_BLENDWEIGHT, 0);
	const D3DVERTEXELEMENT9 *const indices = find_element(declaration, D3DDECLUSAGE_BLENDINDICES, 0);
	const DWORD vertices = mesh->lpVtbl->GetNumVertices(mesh), size = mesh->lpVtbl->GetNumBytesPerVertex(mesh);
	if ((!weights && !indices) || (!indices && !table) || (weights && weights->Type > D3DDECLTYPE_FLOAT4))
		return D3DERR_INVALIDCALL;
	const UINT given = weights ? weights->Type + 1u : 0, all = MIN(given + 1, BLENDED);
	if (table && FAILED(result = mesh->lpVtbl->GetAttributeTable(mesh, NULL, &groups)))
		return result;
	DWORD *const own_vertices = ALLOC((size_t)vertices * BLENDED * sizeof *own_vertices);
	float *const own_weights = ALLOC((size_t)vertices * BLENDED * sizeof *own_weights);
	DWORD *const own_bones = ALLOC((size_t)vertices * BLENDED * sizeof *own_bones);
	DWORD count = 0;
	result = own_vertices && own_weights && own_bones ? D3DXCreateSkinInfo(vertices, declaration, bones, out) : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && SUCCEEDED(result = mesh->lpVtbl->LockVertexBuffer(mesh, D3DLOCK_READONLY, (void **)&data))) {
		for (DWORD vertex = 0; vertex < vertices; ++vertex) {
			const D3DXBONECOMBINATION *group = NULL;
			D3DXVECTOR4 value = {0, 0, 0, 0}, place = {0, 1, 2, 3};
			float rest = 1;
			for (DWORD index = 0; table && index < groups; ++index)
				if (vertex >= table[index].VertexStart && vertex - table[index].VertexStart < table[index].VertexCout)
					group = &table[index];
			if (table && !group)
				continue;
			if (weights)
				read_element(data + (size_t)vertex * size + weights->Offset, weights->Type, &value);
			if (indices)
				read_element(data + (size_t)vertex * size + indices->Offset, D3DDECLTYPE_UBYTE4, &place);
			for (UINT index = 0; index < all; ++index) {
				const float weight = index < given ? (&value.x)[index] : rest;
				const DWORD at = (DWORD)(&place.x)[index], own = group ? group->BoneId[at] : at;
				rest -= weight;
				if (weight <= 1e-6f || own >= bones)
					continue;
				own_vertices[count] = vertex;
				own_weights[count] = weight;
				own_bones[count++] = own;
			}
		}
		mesh->lpVtbl->UnlockVertexBuffer(mesh);
	}
	/* The entries of each bone, in the order of the vertices. */
	DWORD *const some_vertices = ALLOC(MAX(count, 1) * sizeof *some_vertices);
	float *const some_weights = ALLOC(MAX(count, 1) * sizeof *some_weights);
	if (SUCCEEDED(result) && (!some_vertices || !some_weights))
		result = E_OUTOFMEMORY;
	for (DWORD index = 0; SUCCEEDED(result) && index < bones; ++index) {
		DWORD some = 0;
		for (DWORD entry = 0; entry < count; ++entry)
			if (own_bones[entry] == index) {
				some_vertices[some] = own_vertices[entry];
				some_weights[some++] = own_weights[entry];
			}
		result = skin_set_influence(*out, index, some, some_vertices, some_weights);
	}
	FREE(some_vertices);
	FREE(some_weights);
	FREE(own_vertices);
	FREE(own_weights);
	FREE(own_bones);
	if (FAILED(result) && *out) {
		skin_release(*out);
		*out = NULL;
	}
	return result;
}
