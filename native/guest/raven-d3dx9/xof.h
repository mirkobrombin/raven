/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The kinds of objects that the files of meshes have, and how the library reads and writes them. */
#pragma once

#include "mesh.h"

#include <d3dx9xof.h>

extern const GUID X_Animation, X_AnimationKey, X_AnimationOptions, X_AnimationSet, X_AnimTicksPerSecond, X_CompressedAnimationSet, X_DeclData,
	X_EffectDWord, X_EffectFloats, X_EffectInstance, X_EffectParamDWord, X_EffectParamFloats, X_EffectParamString, X_EffectString, X_FaceAdjacency,
	X_Frame, X_FrameTransformMatrix, X_FVFData, X_Material, X_Mesh, X_MeshMaterialList, X_MeshNormals, X_MeshTextureCoords, X_MeshVertexColors,
	X_SkinWeights, X_TextureFilename, X_VertexDuplicationIndices, X_XSkinMeshHeader;

/* A file object that knows the templates of meshes, and with `source` the objects of a file. */
HRESULT create_mesh_file(ID3DXFile **out);
HRESULT open_mesh_file(const void *source, D3DXF_FILELOADOPTIONS kind, ID3DXFileEnumObject **out);

/* The values of an object as they are read one after the other; a read past the end sets `short_of`. */
typedef struct {
	ID3DXFileData *of;
	const BYTE *at, *end;
	BOOL short_of;
} x_values;

HRESULT open_values(ID3DXFileData *of, x_values *out);
void close_values(x_values *values);
DWORD take_dword(x_values *values);
/* `count` things of this size in the object itself, or NULL when it has less. */
const void *take_block(x_values *values, DWORD count, size_t size);
const char *take_name(x_values *values);

/* The name of an object, for the caller to free, or NULL when it has none. */
char *object_name(ID3DXFileData *of);

typedef struct {
	ID3DXBuffer *adjacency, *materials, *effects;
	DWORD material_count;
	ID3DXSkinInfo *skin;
	ID3DXMesh *mesh;
} loaded_mesh;

void free_loaded(loaded_mesh *own);
HRESULT load_mesh_object(ID3DXFileData *of, DWORD flags, IDirect3DDevice9 *device, BOOL skins, loaded_mesh *out);

/* A buffer of values to give to a new object. */
typedef struct {
	BYTE *data;
	size_t size, room;
	BOOL failed;
} x_pack;

void pack(x_pack *to, const void *data, size_t size);
void pack_dword(x_pack *to, DWORD value);
/* Makes the object from the values, whose memory goes. Both parents are not needed: the first that is there counts. */
HRESULT add_object(ID3DXFileSaveObject *file, ID3DXFileSaveData *parent, const GUID *kind, const char *name, x_pack *values, ID3DXFileSaveData **out);
HRESULT save_mesh_object(ID3DXFileSaveObject *file, ID3DXFileSaveData *parent, const char *name, ID3DXMesh *mesh, const DWORD *adjacency,
	ID3DXSkinInfo *skin, const D3DXMATERIAL *materials, const D3DXEFFECTINSTANCE *effects, DWORD material_count, ID3DXFileSaveData **out);
