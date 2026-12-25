/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Meshes into files, with the objects that the loading of them reads back. */
#include "xof.h"

typedef struct {
	const BYTE *vertices;
	DWORD vertex_count, face_count, stride;
	const DWORD *indices;
	D3DVERTEXELEMENT9 list[MAX_FVF_DECL_SIZE];
} saved;

static const BYTE *value_of(const saved *own, const D3DVERTEXELEMENT9 *element, DWORD vertex)
{
	return own->vertices + (size_t)vertex * own->stride + element->Offset;
}

/* The count and the values of all vertices as this many plain numbers each. */
static void pack_column(const saved *own, const D3DVERTEXELEMENT9 *element, UINT numbers, x_pack *to)
{
	pack_dword(to, own->vertex_count);
	for (DWORD vertex = 0; vertex < own->vertex_count; ++vertex) {
		D3DXVECTOR4 value;
		read_element(value_of(own, element, vertex), element->Type, &value);
		pack(to, &value, numbers * sizeof(float));
	}
}

static void pack_faces(const saved *own, x_pack *to)
{
	pack_dword(to, own->face_count);
	for (DWORD face = 0; face < own->face_count; ++face) {
		pack_dword(to, 3);
		pack(to, &own->indices[face * 3], 3 * sizeof(DWORD));
	}
}

static HRESULT add_effect(ID3DXFileSaveData *parent, const D3DXEFFECTINSTANCE *effect)
{
	x_pack values = {0};
	ID3DXFileSaveData *made;
	pack(&values, &effect->pEffectFilename, sizeof effect->pEffectFilename);
	HRESULT result = add_object(NULL, parent, &X_EffectInstance, NULL, &values, &made);
	if (FAILED(result))
		return result;
	for (DWORD index = 0; SUCCEEDED(result) && index < effect->NumDefaults; ++index) {
		const D3DXEFFECTDEFAULT *const one = &effect->pDefaults[index];
		const BOOL text = one->Type == D3DXEDT_STRING, floats = one->Type == D3DXEDT_FLOATS;
		pack(&values, &one->pParamName, sizeof one->pParamName);
		if (floats)
			pack_dword(&values, one->NumBytes / 4);
		if (text)
			pack(&values, &one->pValue, sizeof one->pValue);
		else
			pack(&values, one->pValue, floats ? one->NumBytes & ~3u : 4);
		result = add_object(NULL, made, text ? &X_EffectParamString : floats ? &X_EffectParamFloats : &X_EffectParamDWord, NULL, &values, NULL);
	}
	made->lpVtbl->Release(made);
	return result;
}

static HRESULT add_materials(const saved *own, ID3DXFileSaveData *parent, ID3DXMesh *mesh, const D3DXMATERIAL *materials,
	const D3DXEFFECTINSTANCE *effects, DWORD count)
{
	x_pack values = {0};
	ID3DXFileSaveData *list, *made;
	DWORD *attributes;
	HRESULT result = mesh->lpVtbl->LockAttributeBuffer(mesh, D3DLOCK_READONLY, &attributes);
	if (FAILED(result))
		return result;
	pack_dword(&values, count);
	pack_dword(&values, own->face_count);
	pack(&values, attributes, own->face_count * sizeof *attributes);
	mesh->lpVtbl->UnlockAttributeBuffer(mesh);
	if (FAILED(result = add_object(NULL, parent, &X_MeshMaterialList, NULL, &values, &list)))
		return result;
	for (DWORD index = 0; SUCCEEDED(result) && index < count; ++index) {
		static const D3DMATERIAL9 plain = {{0.5f, 0.5f, 0.5f, 0}, {0}, {0.5f, 0.5f, 0.5f, 0}, {0}, 0};
		const D3DMATERIAL9 *const look = materials ? &materials[index].MatD3D : &plain;
		pack(&values, &look->Diffuse, sizeof look->Diffuse);
		pack(&values, &look->Power, sizeof look->Power);
		pack(&values, &look->Specular, 3 * sizeof(float));
		pack(&values, &look->Emissive, 3 * sizeof(float));
		if (FAILED(result = add_object(NULL, list, &X_Material, NULL, &values, &made)))
			break;
		if (materials && materials[index].pTextureFilename && *materials[index].pTextureFilename) {
			pack(&values, &materials[index].pTextureFilename, sizeof(char *));
			result = add_object(NULL, made, &X_TextureFilename, NULL, &values, NULL);
		}
		if (SUCCEEDED(result) && effects && effects[index].pEffectFilename)
			result = add_effect(made, &effects[index]);
		made->lpVtbl->Release(made);
	}
	list->lpVtbl->Release(list);
	return result;
}
