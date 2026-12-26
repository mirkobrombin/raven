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

/* The values that have no object of their own kind go together, described by their declaration. */
static HRESULT add_declared(const saved *own, ID3DXFileSaveData *parent, const BOOL *done)
{
	x_pack values = {0};
	DWORD count = 0, size = 0;
	for (UINT index = 0; own->list[index].Stream != 0xff; ++index)
		if (!done[index]) {
			++count;
			size += element_size(own->list[index].Type);
		}
	if (!count)
		return D3D_OK;
	pack_dword(&values, count);
	for (UINT index = 0; own->list[index].Stream != 0xff; ++index)
		if (!done[index]) {
			const DWORD described[] = {own->list[index].Type, own->list[index].Method, own->list[index].Usage, own->list[index].UsageIndex};
			pack(&values, described, sizeof described);
		}
	pack_dword(&values, size / 4 * own->vertex_count);
	for (DWORD vertex = 0; vertex < own->vertex_count; ++vertex)
		for (UINT index = 0; own->list[index].Stream != 0xff; ++index)
			if (!done[index])
				pack(&values, value_of(own, &own->list[index], vertex), element_size(own->list[index].Type));
	return add_object(NULL, parent, &X_DeclData, NULL, &values, NULL);
}

/* Which vertices lie at the same place, for faces that share only those to be neighbours again. */
static HRESULT add_duplicates(ID3DXFileSaveData *parent, ID3DXMesh *mesh, const saved *own, const DWORD *adjacency)
{
	x_pack values = {0};
	DWORD *const points = ALLOC(MAX(own->vertex_count, 1) * sizeof *points), originals = 0;
	HRESULT result = points ? mesh->lpVtbl->ConvertAdjacencyToPointReps(mesh, adjacency, points) : E_OUTOFMEMORY;
	if (SUCCEEDED(result)) {
		for (DWORD vertex = 0; vertex < own->vertex_count; ++vertex)
			originals += points[vertex] == vertex;
		pack_dword(&values, own->vertex_count);
		pack_dword(&values, originals);
		pack(&values, points, own->vertex_count * sizeof *points);
		result = add_object(NULL, parent, &X_VertexDuplicationIndices, NULL, &values, NULL);
	}
	FREE(points);
	return result;
}

static HRESULT add_skin(ID3DXFileSaveData *parent, ID3DXMesh *mesh, ID3DXSkinInfo *skin)
{
	const DWORD bones = skin->lpVtbl->GetNumBones(skin);
	DWORD by_vertex = 0, by_face = 0;
	IDirect3DIndexBuffer9 *indices;
	x_pack values = {0};
	HRESULT result = skin->lpVtbl->GetMaxVertexInfluences(skin, &by_vertex);
	if (SUCCEEDED(result) && SUCCEEDED(result = mesh->lpVtbl->GetIndexBuffer(mesh, &indices))) {
		result = skin->lpVtbl->GetMaxFaceInfluences(skin, indices, mesh->lpVtbl->GetNumFaces(mesh), &by_face);
		IDirect3DIndexBuffer9_Release(indices);
	}
	if (FAILED(result))
		return result;
	const WORD header[] = {(WORD)by_vertex, (WORD)by_face, (WORD)bones};
	pack(&values, header, sizeof header);
	result = add_object(NULL, parent, &X_XSkinMeshHeader, NULL, &values, NULL);
	for (DWORD bone = 0; SUCCEEDED(result) && bone < bones; ++bone) {
		const DWORD count = skin->lpVtbl->GetNumBoneInfluences(skin, bone);
		const char *given = skin->lpVtbl->GetBoneName(skin, bone), *const name = given ? given : "";
		DWORD *const vertices = ALLOC(MAX(count, 1) * sizeof *vertices);
		float *const weights = ALLOC(MAX(count, 1) * sizeof *weights);
		result = !vertices || !weights ? E_OUTOFMEMORY : count ? skin->lpVtbl->GetBoneInfluence(skin, bone, vertices, weights) : D3D_OK;
		if (SUCCEEDED(result)) {
			pack(&values, &name, sizeof name);
			pack_dword(&values, count);
			pack(&values, vertices, count * sizeof *vertices);
			pack(&values, weights, count * sizeof *weights);
			pack(&values, skin->lpVtbl->GetBoneOffsetMatrix(skin, bone), sizeof(D3DXMATRIX));
			result = add_object(NULL, parent, &X_SkinWeights, NULL, &values, NULL);
		}
		FREE(vertices);
		FREE(weights);
	}
	return result;
}

static HRESULT add_colors(const saved *own, ID3DXFileSaveData *parent, const D3DVERTEXELEMENT9 *element)
{
	x_pack values = {0};
	pack_dword(&values, own->vertex_count);
	for (DWORD vertex = 0; vertex < own->vertex_count; ++vertex) {
		D3DXVECTOR4 color;
		read_element(value_of(own, element, vertex), element->Type, &color);
		pack_dword(&values, vertex);
		pack(&values, &color, sizeof color);
	}
	return add_object(NULL, parent, &X_MeshVertexColors, NULL, &values, NULL);
}

static HRESULT add_parts(const saved *own, ID3DXFileSaveData *made)
{
	BOOL done[MAX_FVF_DECL_SIZE] = {FALSE};
	HRESULT result = D3D_OK;
	for (UINT index = 0; SUCCEEDED(result) && own->list[index].Stream != 0xff; ++index) {
		const D3DVERTEXELEMENT9 *const element = &own->list[index];
		x_pack values = {0};
		if (element->UsageIndex)
			continue;
		done[index] = TRUE;
		if (element->Usage == D3DDECLUSAGE_NORMAL && element->Type == D3DDECLTYPE_FLOAT3) {
			pack_column(own, element, 3, &values);
			pack_faces(own, &values);
			result = add_object(NULL, made, &X_MeshNormals, NULL, &values, NULL);
		} else if (element->Usage == D3DDECLUSAGE_TEXCOORD && element->Type == D3DDECLTYPE_FLOAT2) {
			pack_column(own, element, 2, &values);
			result = add_object(NULL, made, &X_MeshTextureCoords, NULL, &values, NULL);
		} else if (element->Usage == D3DDECLUSAGE_COLOR && element->Type == D3DDECLTYPE_D3DCOLOR) {
			result = add_colors(own, made, element);
		} else if (element->Usage != D3DDECLUSAGE_POSITION) {
			done[index] = FALSE;
		}
	}
	return SUCCEEDED(result) ? add_declared(own, made, done) : result;
}

HRESULT save_mesh_object(ID3DXFileSaveObject *file, ID3DXFileSaveData *parent, const char *name, ID3DXMesh *mesh, const DWORD *adjacency,
	ID3DXSkinInfo *skin, const D3DXMATERIAL *materials, const D3DXEFFECTINSTANCE *effects, DWORD material_count, ID3DXFileSaveData **out)
{
	saved own = {0};
	ID3DXFileSaveData *made = NULL;
	x_pack values = {0};
	void *vertices;
	HRESULT result = mesh->lpVtbl->GetDeclaration(mesh, own.list);
	const D3DVERTEXELEMENT9 *const place = SUCCEEDED(result) ? find_element(own.list, D3DDECLUSAGE_POSITION, 0) : NULL;
	if (!place)
		return FAILED(result) ? result : D3DERR_INVALIDCALL;
	own.vertex_count = mesh->lpVtbl->GetNumVertices(mesh);
	own.face_count = mesh->lpVtbl->GetNumFaces(mesh);
	own.stride = mesh->lpVtbl->GetNumBytesPerVertex(mesh);
	DWORD *const indices = read_indices((ID3DXBaseMesh *)mesh);
	if (!indices)
		return E_OUTOFMEMORY;
	own.indices = indices;
	if (SUCCEEDED(result = mesh->lpVtbl->LockVertexBuffer(mesh, D3DLOCK_READONLY, &vertices))) {
		own.vertices = vertices;
		pack_column(&own, place, 3, &values);
		pack_faces(&own, &values);
		result = add_object(file, parent, &X_Mesh, name, &values, &made);
		if (SUCCEEDED(result))
			result = add_parts(&own, made);
		mesh->lpVtbl->UnlockVertexBuffer(mesh);
	}
	if (SUCCEEDED(result) && material_count)
		result = add_materials(&own, made, mesh, materials, effects, material_count);
	if (SUCCEEDED(result) && adjacency)
		result = add_duplicates(made, mesh, &own, adjacency);
	if (SUCCEEDED(result) && skin)
		result = add_skin(made, mesh, skin);
	FREE(indices);
	if (made && out && SUCCEEDED(result))
		*out = made;
	else if (made)
		made->lpVtbl->Release(made);
	return result;
}

static HRESULT save_file(const void *path, D3DXF_FILESAVEOPTIONS kind, ID3DXMesh *mesh, const DWORD *adjacency, const D3DXMATERIAL *materials,
	const D3DXEFFECTINSTANCE *effects, DWORD count, DWORD format)
{
	ID3DXFileSaveObject *object = NULL;
	ID3DXFile *file;
	if (!path || !mesh)
		return D3DERR_INVALIDCALL;
	HRESULT result = create_mesh_file(&file);
	if (FAILED(result))
		return result;
	if (SUCCEEDED(result = file->lpVtbl->CreateSaveObject(file, path, kind, format, &object)) &&
		SUCCEEDED(result = save_mesh_object(object, NULL, NULL, mesh, adjacency, NULL, materials, effects, count, NULL)))
		result = object->lpVtbl->Save(object);
	if (object)
		object->lpVtbl->Release(object);
	file->lpVtbl->Release(file);
	return result;
}

HRESULT WINAPI D3DXSaveMeshToXA(const char *path, ID3DXMesh *mesh, const DWORD *adjacency, const D3DXMATERIAL *materials,
	const D3DXEFFECTINSTANCE *effects, DWORD count, DWORD format)
{
	return save_file(path, D3DXF_FILESAVE_TOFILE, mesh, adjacency, materials, effects, count, format);
}

HRESULT WINAPI D3DXSaveMeshToXW(const WCHAR *path, ID3DXMesh *mesh, const DWORD *adjacency, const D3DXMATERIAL *materials,
	const D3DXEFFECTINSTANCE *effects, DWORD count, DWORD format)
{
	return save_file(path, D3DXF_FILESAVE_TOWFILE, mesh, adjacency, materials, effects, count, format);
}
