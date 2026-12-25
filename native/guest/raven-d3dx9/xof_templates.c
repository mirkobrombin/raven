/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The templates of the files of meshes, as the documentation of the format gives them. */
#include "xof.h"

#define ID(name, a, b, c, d, e, f, g, h, i, j, k) const GUID X_##name = {a, b, c, {d, e, f, g, h, i, j, k}}
ID(Animation, 0x3d82ab4f, 0x62da, 0x11cf, 0xab, 0x39, 0x00, 0x20, 0xaf, 0x71, 0xe4, 0x33);
ID(AnimationKey, 0x10dd46a8, 0x775b, 0x11cf, 0x8f, 0x52, 0x00, 0x40, 0x33, 0x35, 0x94, 0xa3);
ID(AnimationOptions, 0xe2bf56c0, 0x840f, 0x11cf, 0x8f, 0x52, 0x00, 0x40, 0x33, 0x35, 0x94, 0xa3);
ID(AnimationSet, 0x3d82ab50, 0x62da, 0x11cf, 0xab, 0x39, 0x00, 0x20, 0xaf, 0x71, 0xe4, 0x33);
ID(AnimTicksPerSecond, 0x9e415a43, 0x7ba6, 0x4a73, 0x87, 0x43, 0xb7, 0x3d, 0x47, 0xe8, 0x84, 0x76);
ID(CompressedAnimationSet, 0x7f9b00b3, 0xf125, 0x4890, 0x87, 0x6e, 0x1c, 0x42, 0xbf, 0x69, 0x7c, 0x4d);
ID(DeclData, 0xbf22e553, 0x292c, 0x4781, 0x9f, 0xea, 0x62, 0xbd, 0x55, 0x4b, 0xdd, 0x93);
ID(EffectDWord, 0x622c0ed0, 0x956e, 0x4da9, 0x90, 0x8a, 0x2a, 0xf9, 0x4f, 0x3c, 0xe7, 0x16);
ID(EffectFloats, 0xf1cfe2b3, 0x0de3, 0x4e28, 0xaf, 0xa1, 0x15, 0x5a, 0x75, 0x0a, 0x28, 0x2d);
ID(EffectInstance, 0xe331f7e4, 0x0559, 0x4cc2, 0x8e, 0x99, 0x1c, 0xec, 0x16, 0x57, 0x92, 0x8f);
ID(EffectParamDWord, 0xe13963bc, 0xae51, 0x4c5d, 0xb0, 0x0f, 0xcf, 0xa3, 0xa9, 0xd9, 0x7c, 0xe5);
ID(EffectParamFloats, 0x3014b9a0, 0x62f5, 0x478c, 0x9b, 0x86, 0xe4, 0xac, 0x9f, 0x4e, 0x41, 0x8b);
ID(EffectParamString, 0x1dbc4c88, 0x94c1, 0x46ee, 0x90, 0x76, 0x2c, 0x28, 0x81, 0x8c, 0x94, 0x81);
ID(EffectString, 0xd55b097e, 0xbdb6, 0x4c52, 0xb0, 0x3d, 0x60, 0x51, 0xc8, 0x9d, 0x0e, 0x42);
ID(FaceAdjacency, 0xa64c844a, 0xe282, 0x4756, 0x8b, 0x80, 0x25, 0x0c, 0xde, 0x04, 0x39, 0x8c);
ID(Frame, 0x3d82ab46, 0x62da, 0x11cf, 0xab, 0x39, 0x00, 0x20, 0xaf, 0x71, 0xe4, 0x33);
ID(FrameTransformMatrix, 0xf6f23f41, 0x7686, 0x11cf, 0x8f, 0x52, 0x00, 0x40, 0x33, 0x35, 0x94, 0xa3);
ID(FVFData, 0xb6e70a0e, 0x8ef9, 0x4e83, 0x94, 0xad, 0xec, 0xc8, 0xb0, 0xc0, 0x48, 0x97);
ID(Material, 0x3d82ab4d, 0x62da, 0x11cf, 0xab, 0x39, 0x00, 0x20, 0xaf, 0x71, 0xe4, 0x33);
ID(Mesh, 0x3d82ab44, 0x62da, 0x11cf, 0xab, 0x39, 0x00, 0x20, 0xaf, 0x71, 0xe4, 0x33);
ID(MeshMaterialList, 0xf6f23f42, 0x7686, 0x11cf, 0x8f, 0x52, 0x00, 0x40, 0x33, 0x35, 0x94, 0xa3);
ID(MeshNormals, 0xf6f23f43, 0x7686, 0x11cf, 0x8f, 0x52, 0x00, 0x40, 0x33, 0x35, 0x94, 0xa3);
ID(MeshTextureCoords, 0xf6f23f40, 0x7686, 0x11cf, 0x8f, 0x52, 0x00, 0x40, 0x33, 0x35, 0x94, 0xa3);
ID(MeshVertexColors, 0x1630b821, 0x7842, 0x11cf, 0x8f, 0x52, 0x00, 0x40, 0x33, 0x35, 0x94, 0xa3);
ID(SkinWeights, 0x6f0d123b, 0xbad2, 0x4167, 0xa0, 0xd0, 0x80, 0x22, 0x4f, 0x25, 0xfa, 0xbb);
ID(TextureFilename, 0xa42790e1, 0x7810, 0x11cf, 0x8f, 0x52, 0x00, 0x40, 0x33, 0x35, 0x94, 0xa3);
ID(VertexDuplicationIndices, 0xb8d65549, 0xd7c9, 0x4995, 0x89, 0xcf, 0x53, 0xa9, 0xa8, 0xb0, 0x31, 0xe3);
ID(XSkinMeshHeader, 0x3cf169ce, 0xff7c, 0x44ab, 0x93, 0xc0, 0xf7, 0x8f, 0x62, 0xd1, 0x72, 0xe2);

static const char text[] =
	"xof 0303txt 0032\n"
	"template Header { <3D82AB43-62DA-11CF-AB39-0020AF71E433> WORD major; WORD minor; DWORD flags; }\n"
	"template Vector { <3D82AB5E-62DA-11CF-AB39-0020AF71E433> FLOAT x; FLOAT y; FLOAT z; }\n"
	"template Coords2d { <F6F23F44-7686-11CF-8F52-0040333594A3> FLOAT u; FLOAT v; }\n"
	"template Matrix4x4 { <F6F23F45-7686-11CF-8F52-0040333594A3> array FLOAT matrix[16]; }\n"
	"template ColorRGBA { <35FF44E0-6C7C-11CF-8F52-0040333594A3> FLOAT red; FLOAT green; FLOAT blue; FLOAT alpha; }\n"
	"template ColorRGB { <D3E16E81-7835-11CF-8F52-0040333594A3> FLOAT red; FLOAT green; FLOAT blue; }\n"
	"template IndexedColor { <1630B820-7842-11CF-8F52-0040333594A3> DWORD index; ColorRGBA indexColor; }\n"
	"template Boolean { <537DA6A0-CA37-11D0-941C-0080C80CFA7B> DWORD truefalse; }\n"
	"template Boolean2d { <4885AE63-78E8-11CF-8F52-0040333594A3> Boolean u; Boolean v; }\n"
	"template MaterialWrap { <4885AE60-78E8-11CF-8F52-0040333594A3> Boolean u; Boolean v; }\n"
	"template TextureFilename { <A42790E1-7810-11CF-8F52-0040333594A3> STRING filename; }\n"
	"template Material { <3D82AB4D-62DA-11CF-AB39-0020AF71E433> ColorRGBA faceColor; FLOAT power; ColorRGB specularColor; ColorRGB emissiveColor; [...] }\n"
	"template MeshFace { <3D82AB5F-62DA-11CF-AB39-0020AF71E433> DWORD nFaceVertexIndices; array DWORD faceVertexIndices[nFaceVertexIndices]; }\n"
	"template MeshFaceWraps { <ED1EC5C0-C0A8-11D0-941C-0080C80CFA7B> DWORD nFaceWrapValues; array Boolean2d faceWrapValues[nFaceWrapValues]; }\n"
	"template MeshTextureCoords { <F6F23F40-7686-11CF-8F52-0040333594A3> DWORD nTextureCoords; array Coords2d textureCoords[nTextureCoords]; }\n"
	"template MeshMaterialList { <F6F23F42-7686-11CF-8F52-0040333594A3> DWORD nMaterials; DWORD nFaceIndexes; array DWORD faceIndexes[nFaceIndexes];"
	" [Material <3D82AB4D-62DA-11CF-AB39-0020AF71E433>] }\n"
	"template MeshNormals { <F6F23F43-7686-11CF-8F52-0040333594A3> DWORD nNormals; array Vector normals[nNormals]; DWORD nFaceNormals;"
	" array MeshFace faceNormals[nFaceNormals]; }\n"
	"template MeshVertexColors { <1630B821-7842-11CF-8F52-0040333594A3> DWORD nVertexColors; array IndexedColor vertexColors[nVertexColors]; }\n"
	"template Mesh { <3D82AB44-62DA-11CF-AB39-0020AF71E433> DWORD nVertices; array Vector vertices[nVertices]; DWORD nFaces; array MeshFace faces[nFaces];"
	" [...] }\n"
	"template FrameTransformMatrix { <F6F23F41-7686-11CF-8F52-0040333594A3> Matrix4x4 frameMatrix; }\n"
	"template Frame { <3D82AB46-62DA-11CF-AB39-0020AF71E433> [...] }\n"
	"template FloatKeys { <10DD46A9-775B-11CF-8F52-0040333594A3> DWORD nValues; array FLOAT values[nValues]; }\n"
	"template TimedFloatKeys { <F406B180-7B3B-11CF-8F52-0040333594A3> DWORD time; FloatKeys tfkeys; }\n"
	"template AnimationKey { <10DD46A8-775B-11CF-8F52-0040333594A3> DWORD keyType; DWORD nKeys; array TimedFloatKeys keys[nKeys]; }\n"
	"template AnimationOptions { <E2BF56C0-840F-11CF-8F52-0040333594A3> DWORD openclosed; DWORD positionquality; }\n"
	"template Animation { <3D82AB4F-62DA-11CF-AB39-0020AF71E433> [...] }\n"
	"template AnimationSet { <3D82AB50-62DA-11CF-AB39-0020AF71E433> [Animation <3D82AB4F-62DA-11CF-AB39-0020AF71E433>] }\n"
	"template AnimTicksPerSecond { <9E415A43-7BA6-4A73-8743-B73D47E88476> DWORD AnimTicksPerSecond; }\n"
	"template CompressedAnimationSet { <7F9B00B3-F125-4890-876E-1C42BF697C4D> DWORD CompressedBlockSize; FLOAT TicksPerSec; DWORD PlaybackType;"
	" DWORD BufferLength; array DWORD CompressedData[BufferLength]; }\n"
	"template XSkinMeshHeader { <3CF169CE-FF7C-44AB-93C0-F78F62D172E2> WORD nMaxSkinWeightsPerVertex; WORD nMaxSkinWeightsPerFace; WORD nBones; }\n"
	"template VertexDuplicationIndices { <B8D65549-D7C9-4995-89CF-53A9A8B031E3> DWORD nIndices; DWORD nOriginalVertices; array DWORD indices[nIndices]; }\n"
	"template FaceAdjacency { <A64C844A-E282-4756-8B80-250CDE04398C> DWORD nIndices; array DWORD indices[nIndices]; }\n"
	"template SkinWeights { <6F0D123B-BAD2-4167-A0D0-80224F25FABB> STRING transformNodeName; DWORD nWeights; array DWORD vertexIndices[nWeights];"
	" array FLOAT weights[nWeights]; Matrix4x4 matrixOffset; }\n"
	"template FVFData { <B6E70A0E-8EF9-4E83-94AD-ECC8B0C04897> DWORD dwFVF; DWORD nDWords; array DWORD data[nDWords]; }\n"
	"template VertexElement { <F752461C-1E23-48F6-B9F8-8350850F336F> DWORD Type; DWORD Method; DWORD Usage; DWORD UsageIndex; }\n"
	"template DeclData { <BF22E553-292C-4781-9FEA-62BD554BDD93> DWORD nElements; array VertexElement Elements[nElements]; DWORD nDWords;"
	" array DWORD data[nDWords]; }\n"
	"template EffectString { <D55B097E-BDB6-4C52-B03D-6051C89D0E42> STRING Value; }\n"
	"template EffectDWord { <622C0ED0-956E-4DA9-908A-2AF94F3CE716> DWORD Value; }\n"
	"template EffectFloats { <F1CFE2B3-0DE3-4E28-AFA1-155A750A282D> DWORD nFloats; array FLOAT Floats[nFloats]; }\n"
	"template EffectParamString { <1DBC4C88-94C1-46EE-9076-2C28818C9481> STRING ParamName; STRING Value; }\n"
	"template EffectParamDWord { <E13963BC-AE51-4C5D-B00F-CFA3A9D97CE5> STRING ParamName; DWORD Value; }\n"
	"template EffectParamFloats { <3014B9A0-62F5-478C-9B86-E4AC9F4E418B> STRING ParamName; DWORD nFloats; array FLOAT Floats[nFloats]; }\n"
	"template EffectInstance { <E331F7E4-0559-4CC2-8E99-1CEC1657928F> STRING EffectFilename; [...] }\n";

HRESULT create_mesh_file(ID3DXFile **out)
{
	HRESULT result = D3DXFileCreate(out);
	if (SUCCEEDED(result) && FAILED(result = (*out)->lpVtbl->RegisterTemplates(*out, text, sizeof text - 1))) {
		(*out)->lpVtbl->Release(*out);
		*out = NULL;
	}
	return result;
}

HRESULT open_mesh_file(const void *source, D3DXF_FILELOADOPTIONS kind, ID3DXFileEnumObject **out)
{
	ID3DXFile *file;
	HRESULT result = create_mesh_file(&file);
	if (FAILED(result))
		return result;
	result = file->lpVtbl->CreateEnumObject(file, source, kind, out);
	file->lpVtbl->Release(file);
	return result;
}

/* ---- values ---- */

/* The object stays as long as its values are read, also when the one who found it lets it go. */

HRESULT open_values(ID3DXFileData *of, x_values *out)
{
	const void *data;
	SIZE_T size;
	const HRESULT result = of->lpVtbl->Lock(of, &size, &data);
	*out = (x_values){of, data, (const BYTE *)data + size, FALSE};
	if (FAILED(result))
		out->of = NULL;
	else
		of->lpVtbl->AddRef(of);
	return result;
}

void close_values(x_values *values)
{
	if (values->of) {
		values->of->lpVtbl->Unlock(values->of);
		values->of->lpVtbl->Release(values->of);
	}
	values->of = NULL;
}

const void *take_block(x_values *values, DWORD count, size_t size)
{
	const void *const block = values->at;
	if (count > (size_t)(values->end - values->at) / size) {
		values->short_of = TRUE;
		return NULL;
	}
	values->at += count * size;
	return block;
}

DWORD take_dword(x_values *values)
{
	const DWORD *const value = take_block(values, 1, sizeof *value);
	return value ? *value : 0;
}

const char *take_name(x_values *values)
{
	const char *const *const value = take_block(values, 1, sizeof *value);
	return value && *value ? *value : "";
}

char *object_name(ID3DXFileData *of)
{
	SIZE_T size = 0;
	if (FAILED(of->lpVtbl->GetName(of, NULL, &size)) || !size)
		return NULL;
	char *const name = ALLOC(size + 1);
	if (name && SUCCEEDED(of->lpVtbl->GetName(of, name, &size)) && *name)
		return name;
	FREE(name);
	return NULL;
}

void pack(x_pack *to, const void *data, size_t size)
{
	if (to->room - to->size < size) {
		const size_t wanted = MAX(to->room * 2, to->size + size + 256);
		BYTE *const more = grow(to->data, wanted);
		if (!more) {
			to->failed = TRUE;
			return;
		}
		to->data = more;
		to->room = wanted;
	}
	if (size)
		memcpy(to->data + to->size, data, size);
	to->size += size;
}

void pack_dword(x_pack *to, DWORD value)
{
	pack(to, &value, sizeof value);
}

HRESULT add_object(ID3DXFileSaveObject *file, ID3DXFileSaveData *parent, const GUID *kind, const char *name, x_pack *values, ID3DXFileSaveData **out)
{
	ID3DXFileSaveData *made = NULL;
	HRESULT result = E_OUTOFMEMORY;
	if (!values->failed)
		result = parent ? parent->lpVtbl->AddDataObject(parent, kind, name, NULL, values->size, values->data, &made) :
			file->lpVtbl->AddDataObject(file, kind, name, NULL, values->size, values->data, &made);
	FREE(values->data);
	memset(values, 0, sizeof *values);
	if (SUCCEEDED(result) && out)
		*out = made;
	else if (made)
		made->lpVtbl->Release(made);
	return result;
}
