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
