/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Whole scenes in files: frames, the meshes in them and the animations that move them. */
#include "xof.h"

/* What the library takes for the ticks of a second in every file, whatever AnimTicksPerSecond says, and the size of a loaded controller. */
enum { FILE_TICKS = 4800, LOADED_TRACKS = 2, LOADED_EVENTS = 30 };

typedef struct {
	IDirect3DDevice9 *device;
	DWORD flags;
	ID3DXAllocateHierarchy *maker;
	ID3DXLoadUserData *extra;
} scene;

/* ---- frames and meshes ---- */

static void *buffer_of(ID3DXBuffer *own)
{
	return own ? ID3DXBuffer_GetBufferPointer(own) : NULL;
}

static BOOL is_of_mesh(const GUID *kind)
{
	const GUID *const known[] = {&X_MeshNormals, &X_MeshTextureCoords, &X_MeshVertexColors, &X_MeshMaterialList, &X_DeclData, &X_FVFData,
		&X_VertexDuplicationIndices, &X_FaceAdjacency, &X_XSkinMeshHeader, &X_SkinWeights};
	for (UINT index = 0; index < COUNT(known); ++index)
		if (IsEqualGUID(kind, known[index]))
			return TRUE;
	return FALSE;
}

static HRESULT load_container(const scene *own, ID3DXFileData *of, D3DXMESHCONTAINER **out)
{
	loaded_mesh loaded;
	SIZE_T children = 0;
	HRESULT result = load_mesh_object(of, own->flags, own->device, TRUE, &loaded);
	/* A mesh without anything in it makes no container. */
	if (FAILED(result))
		return result == D3DXERR_LOADEDMESHASNODATA ? D3D_OK : result;
	const D3DXMESHDATA data = {.Type = D3DXMESHTYPE_MESH, .pMesh = loaded.mesh};
	char *const name = object_name(of);
	result = own->maker->lpVtbl->CreateMeshContainer(own->maker, name ? name : "", &data, buffer_of(loaded.materials), buffer_of(loaded.effects),
		loaded.material_count, buffer_of(loaded.adjacency), loaded.skin, out);
	FREE(name);
	free_loaded(&loaded);
	if (FAILED(result) || !own->extra || !*out)
		return result;
	of->lpVtbl->GetChildren(of, &children);
	for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
		ID3DXFileData *child;
		GUID kind;
		if (FAILED(result = of->lpVtbl->GetChild(of, index, &child)))
			break;
		child->lpVtbl->GetType(child, &kind);
		if (!is_of_mesh(&kind))
			result = own->extra->lpVtbl->LoadMeshChildData(own->extra, *out, child);
		child->lpVtbl->Release(child);
	}
	return result;
}

static HRESULT make_frame(const scene *own, const char *name, D3DXFRAME **out)
{
	const HRESULT result = own->maker->lpVtbl->CreateFrame(own->maker, name, out);
	if (SUCCEEDED(result) && *out)
		D3DXMatrixIdentity(&(*out)->TransformationMatrix);
	return FAILED(result) || !*out ? E_FAIL : D3D_OK;
}

static HRESULT load_frame(const scene *own, ID3DXFileData *of, UINT depth, D3DXFRAME **out)
{
	char *const name = object_name(of);
	SIZE_T children = 0;
	HRESULT result = depth > 200 ? E_FAIL : make_frame(own, name ? name : "", out);
	FREE(name);
	if (FAILED(result))
		return result;
	D3DXFRAME *const frame = *out, **below = &frame->pFrameFirstChild;
	D3DXMESHCONTAINER **container = &frame->pMeshContainer;
	of->lpVtbl->GetChildren(of, &children);
	for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
		ID3DXFileData *child;
		x_values values;
		GUID kind;
		if (FAILED(result = of->lpVtbl->GetChild(of, index, &child)))
			break;
		child->lpVtbl->GetType(child, &kind);
		if (IsEqualGUID(&kind, &X_Mesh)) {
			result = load_container(own, child, container);
			if (*container)
				container = &(*container)->pNextMeshContainer;
		} else if (IsEqualGUID(&kind, &X_Frame)) {
			result = load_frame(own, child, depth + 1, below);
			if (*below)
				below = &(*below)->pFrameSibling;
		} else if (IsEqualGUID(&kind, &X_FrameTransformMatrix)) {
			if (SUCCEEDED(result = open_values(child, &values))) {
				const void *const from = take_block(&values, 1, sizeof frame->TransformationMatrix);
				if (from)
					memcpy(&frame->TransformationMatrix, from, sizeof frame->TransformationMatrix);
				close_values(&values);
			}
		} else if (own->extra) {
			result = own->extra->lpVtbl->LoadFrameChildData(own->extra, frame, child);
		}
		child->lpVtbl->Release(child);
	}
	return result;
}

/* ---- animations ---- */

typedef struct {
	char *name;
	D3DXKEY_VECTOR3 *scales, *moves;
	D3DXKEY_QUATERNION *turns;
	UINT scale_count, move_count, turn_count;
} keys;

static void free_keys(keys *own)
{
	FREE(own->name);
	FREE(own->scales);
	FREE(own->moves);
	FREE(own->turns);
}

enum { KEY_ROTATION, KEY_SCALE, KEY_TRANSLATION, KEY_MATRIX = 4 };

/* Each key of a file is a time, how many values it has, and those. */
static const float *take_key(x_values *values, UINT wanted, float *time)
{
	*time = (float)take_dword(values);
	const DWORD count = take_dword(values);
	const float *const from = take_block(values, count, sizeof *from);
	return count >= wanted ? from : NULL;
}

static HRESULT load_vectors(x_values *values, DWORD count, D3DXKEY_VECTOR3 **list, UINT *used)
{
	if (*list)
		return D3D_OK;
	if (!(*list = ALLOC(MAX(count, 1) * sizeof **list)))
		return E_OUTOFMEMORY;
	for (*used = 0; *used < count; ++*used) {
		D3DXKEY_VECTOR3 *const one = &(*list)[*used];
		const float *const from = take_key(values, 3, &one->Time);
		if (!from)
			return E_FAIL;
		one->Value = (D3DXVECTOR3){from[0], from[1], from[2]};
	}
	return D3D_OK;
}

static HRESULT load_turns(x_values *values, DWORD count, keys *own)
{
	if (own->turns)
		return D3D_OK;
	if (!(own->turns = ALLOC(MAX(count, 1) * sizeof *own->turns)))
		return E_OUTOFMEMORY;
	for (; own->turn_count < count; ++own->turn_count) {
		D3DXKEY_QUATERNION *const one = &own->turns[own->turn_count];
		const float *const from = take_key(values, 4, &one->Time);
		if (!from)
			return E_FAIL;
		/* The file has w first. */
		one->Value = (D3DXQUATERNION){from[1], from[2], from[3], from[0]};
	}
	return D3D_OK;
}

static HRESULT load_matrices(x_values *values, DWORD count, keys *own)
{
	if (own->scales || own->turns || own->moves)
		return D3D_OK;
	own->scales = ALLOC(MAX(count, 1) * sizeof *own->scales);
	own->turns = ALLOC(MAX(count, 1) * sizeof *own->turns);
	own->moves = ALLOC(MAX(count, 1) * sizeof *own->moves);
	if (!own->scales || !own->turns || !own->moves)
		return E_OUTOFMEMORY;
	for (DWORD index = 0; index < count; ++index) {
		D3DXQUATERNION turn;
		D3DXMATRIX whole;
		float time;
		const float *const from = take_key(values, 16, &time);
		if (!from)
			return E_FAIL;
		memcpy(&whole, from, sizeof whole);
		if (FAILED(D3DXMatrixDecompose(&own->scales[index].Value, &turn, &own->moves[index].Value, &whole)))
			D3DXQuaternionIdentity(&turn);
		own->turns[index].Value = (D3DXQUATERNION){-turn.x, -turn.y, -turn.z, turn.w};
		own->scales[index].Time = own->turns[index].Time = own->moves[index].Time = time;
	}
	own->scale_count = own->turn_count = own->move_count = count;
	return D3D_OK;
}

static HRESULT load_keys(ID3DXFileData *of, keys *own)
{
	x_values values;
	HRESULT result = open_values(of, &values);
	if (FAILED(result))
		return result;
	const DWORD kind = take_dword(&values), count = take_dword(&values);
	/* No key is shorter than a time, a count and three values. */
	if (count > (size_t)(values.end - values.at) / 20)
		result = E_FAIL;
	else if (kind == KEY_ROTATION)
		result = load_turns(&values, count, own);
	else if (kind == KEY_SCALE)
		result = load_vectors(&values, count, &own->scales, &own->scale_count);
	else if (kind == KEY_TRANSLATION)
		result = load_vectors(&values, count, &own->moves, &own->move_count);
	else if (kind == KEY_MATRIX)
		result = load_matrices(&values, count, own);
	close_values(&values);
	return result;
}

static HRESULT load_animation(ID3DXFileData *of, ID3DXKeyframedAnimationSet *to)
{
	keys own = {0};
	SIZE_T children = 0;
	HRESULT result = D3D_OK;
	of->lpVtbl->GetChildren(of, &children);
	for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
		ID3DXFileData *child;
		GUID kind;
		if (FAILED(result = of->lpVtbl->GetChild(of, index, &child)))
			break;
		child->lpVtbl->GetType(child, &kind);
		if (IsEqualGUID(&kind, &X_Frame) && !own.name)
			own.name = object_name(child);
		else if (IsEqualGUID(&kind, &X_AnimationKey))
			result = load_keys(child, &own);
		child->lpVtbl->Release(child);
	}
	if (SUCCEEDED(result) && (!own.name || !(own.scale_count || own.turn_count || own.move_count)))
		result = E_FAIL;
	if (SUCCEEDED(result))
		result = to->lpVtbl->RegisterAnimationSRTKeys(to, own.name, own.scale_count, own.turn_count, own.move_count, own.scales, own.turns, own.moves, NULL);
	free_keys(&own);
	return result;
}

static HRESULT load_set(ID3DXFileData *of, ID3DXAnimationSet **out)
{
	ID3DXKeyframedAnimationSet *made;
	SIZE_T children = 0;
	of->lpVtbl->GetChildren(of, &children);
	if (!children)
		return E_FAIL;
	char *const name = object_name(of);
	HRESULT result = D3DXCreateKeyframedAnimationSet(name ? name : "", FILE_TICKS, D3DXPLAY_LOOP, (UINT)children, 0, NULL, &made);
	FREE(name);
	if (FAILED(result))
		return result;
	/* The library has them the last first. */
	while (SUCCEEDED(result) && children--) {
		ID3DXFileData *child;
		GUID kind;
		if (FAILED(result = of->lpVtbl->GetChild(of, children, &child)))
			break;
		child->lpVtbl->GetType(child, &kind);
		if (IsEqualGUID(&kind, &X_Animation))
			result = load_animation(child, made);
		child->lpVtbl->Release(child);
	}
	if (FAILED(result))
		made->lpVtbl->Release(made);
	else
		*out = (ID3DXAnimationSet *)made;
	return result;
}

static HRESULT load_compressed(ID3DXFileData *of, ID3DXAnimationSet **out)
{
	ID3DXCompressedAnimationSet *made = NULL;
	ID3DXBuffer *data = NULL;
	x_values values;
	float ticks = 0;
	HRESULT result = open_values(of, &values);
	if (FAILED(result))
		return result;
	const DWORD size = take_dword(&values);
	const float *const rate = take_block(&values, 1, sizeof *rate);
	if (rate)
		ticks = *rate;
	const DWORD playback = take_dword(&values), count = take_dword(&values);
	const void *const block = take_block(&values, count, sizeof(DWORD));
	char *const name = object_name(of);
	result = !block || size > (size_t)count * 4 ? E_FAIL : D3DXCreateBuffer(size, &data);
	if (SUCCEEDED(result)) {
		memcpy(ID3DXBuffer_GetBufferPointer(data), block, size);
		result = D3DXCreateCompressedAnimationSet(name ? name : "", ticks, playback, data, 0, NULL, &made);
		ID3DXBuffer_Release(data);
	}
	FREE(name);
	close_values(&values);
	if (SUCCEEDED(result))
		*out = (ID3DXAnimationSet *)made;
	return result;
}

/* The sets of the file, the last first, on a controller that moves the frames; its first track plays the first of them. */
static HRESULT load_animations(ID3DXFileEnumObject *all, SIZE_T children, UINT sets, D3DXFRAME *root, ID3DXAnimationController **out)
{
	ID3DXAnimationController *made = NULL;
	HRESULT result = D3DXCreateAnimationController(D3DXFrameNumNamedMatrices(root), sets, LOADED_TRACKS, LOADED_EVENTS, &made);
	if (FAILED(result) || !made)
		return result;
	result = D3DXFrameRegisterNamedMatrices(root, made);
	while (SUCCEEDED(result) && children--) {
		ID3DXAnimationSet *set = NULL;
		ID3DXFileData *child;
		GUID kind;
		if (FAILED(result = all->lpVtbl->GetChild(all, children, &child)))
			break;
		child->lpVtbl->GetType(child, &kind);
		if (IsEqualGUID(&kind, &X_AnimationSet))
			result = load_set(child, &set);
		else if (IsEqualGUID(&kind, &X_CompressedAnimationSet))
			result = load_compressed(child, &set);
		child->lpVtbl->Release(child);
		if (set) {
			result = made->lpVtbl->RegisterAnimationSet(made, set);
			set->lpVtbl->Release(set);
		}
	}
	if (SUCCEEDED(result)) {
		D3DXTRACK_DESC playing = {D3DXPRIORITY_LOW, 1, 1, 0, TRUE};
		ID3DXAnimationSet *first;
		if (SUCCEEDED(result = made->lpVtbl->GetAnimationSet(made, 0, &first))) {
			made->lpVtbl->SetTrackAnimationSet(made, 0, first);
			made->lpVtbl->SetTrackDesc(made, 0, &playing);
			first->lpVtbl->Release(first);
		}
	}
	if (FAILED(result))
		made->lpVtbl->Release(made);
	else
		*out = made;
	return result;
}

static HRESULT load_scene(const void *source, D3DXF_FILELOADOPTIONS kind, const scene *own, D3DXFRAME **out, ID3DXAnimationController **controller)
{
	D3DXFRAME *root = NULL, **last = &root;
	ID3DXFileEnumObject *all;
	SIZE_T children = 0;
	UINT sets = 0;
	if (!source || !own->device || !own->maker || !out)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_mesh_file(source, kind, &all);
	if (FAILED(result))
		return result;
	if (controller)
		*controller = NULL;
	all->lpVtbl->GetChildren(all, &children);
	for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
		ID3DXFileData *child;
		GUID type;
		if (FAILED(result = all->lpVtbl->GetChild(all, index, &child)))
			break;
		child->lpVtbl->GetType(child, &type);
		if (IsEqualGUID(&type, &X_Mesh)) {
			if (SUCCEEDED(result = make_frame(own, NULL, last)))
				result = load_container(own, child, &(*last)->pMeshContainer);
		} else if (IsEqualGUID(&type, &X_Frame)) {
			result = load_frame(own, child, 0, last);
		} else if (IsEqualGUID(&type, &X_AnimationSet) || IsEqualGUID(&type, &X_CompressedAnimationSet)) {
			++sets;
		} else if (own->extra && !IsEqualGUID(&type, &X_AnimTicksPerSecond)) {
			result = own->extra->lpVtbl->LoadTopLevelData(own->extra, child);
		}
		while (*last)
			last = &(*last)->pFrameSibling;
		child->lpVtbl->Release(child);
	}
	if (SUCCEEDED(result) && !root)
		result = E_FAIL;
	if (SUCCEEDED(result) && root->pFrameSibling) {
		D3DXFRAME *above = NULL;
		if (SUCCEEDED(result = make_frame(own, NULL, &above))) {
			above->pFrameFirstChild = root;
			root = above;
		}
	}
	if (SUCCEEDED(result) && controller && sets)
		result = load_animations(all, children, sets, root, controller);
	all->lpVtbl->Release(all);
	if (SUCCEEDED(result))
		*out = root;
	else if (root)
		D3DXFrameDestroy(root, own->maker);
	return result;
}

HRESULT WINAPI D3DXLoadMeshHierarchyFromXA(const char *path, DWORD flags, IDirect3DDevice9 *device, ID3DXAllocateHierarchy *maker,
	ID3DXLoadUserData *extra, D3DXFRAME **root, ID3DXAnimationController **controller)
{
	const scene own = {device, flags, maker, extra};
	return load_scene(path, D3DXF_FILELOAD_FROMFILE, &own, root, controller);
}

HRESULT WINAPI D3DXLoadMeshHierarchyFromXW(const WCHAR *path, DWORD flags, IDirect3DDevice9 *device, ID3DXAllocateHierarchy *maker,
	ID3DXLoadUserData *extra, D3DXFRAME **root, ID3DXAnimationController **controller)
{
	const scene own = {device, flags, maker, extra};
	return load_scene(path, D3DXF_FILELOAD_FROMWFILE, &own, root, controller);
}

HRESULT WINAPI D3DXLoadMeshHierarchyFromXInMemory(const void *data, DWORD size, DWORD flags, IDirect3DDevice9 *device, ID3DXAllocateHierarchy *maker,
	ID3DXLoadUserData *extra, D3DXFRAME **root, ID3DXAnimationController **controller)
{
	const scene own = {device, flags, maker, extra};
	const D3DXF_FILELOADMEMORY from = {data, size};
	return data && size ? load_scene(&from, D3DXF_FILELOAD_FROMMEMORY, &own, root, controller) : D3DERR_INVALIDCALL;
}

/* ---- saving ---- */

static HRESULT save_frame(ID3DXFileSaveObject *file, ID3DXFileSaveData *parent, const D3DXFRAME *frame, ID3DXSaveUserData *extra)
{
	HRESULT result = D3D_OK;
	for (; SUCCEEDED(result) && frame; frame = frame->pFrameSibling) {
		ID3DXFileSaveData *made, *mesh;
		x_pack values = {0};
		if (FAILED(result = add_object(file, parent, &X_Frame, frame->Name, &values, &made)))
			break;
		pack(&values, &frame->TransformationMatrix, sizeof frame->TransformationMatrix);
		result = add_object(NULL, made, &X_FrameTransformMatrix, NULL, &values, NULL);
		for (const D3DXMESHCONTAINER *own = frame->pMeshContainer; SUCCEEDED(result) && own; own = own->pNextMeshContainer) {
			if (own->MeshData.Type != D3DXMESHTYPE_MESH || !own->MeshData.pMesh)
				continue;
			result = save_mesh_object(NULL, made, own->Name, own->MeshData.pMesh, own->pAdjacency, own->pSkinInfo, own->pMaterials, own->pEffects,
				own->NumMaterials, &mesh);
			if (SUCCEEDED(result) && extra)
				result = extra->lpVtbl->AddMeshChildData(extra, own, file, mesh);
			if (SUCCEEDED(result))
				mesh->lpVtbl->Release(mesh);
		}
		if (SUCCEEDED(result) && extra)
			result = extra->lpVtbl->AddFrameChildData(extra, frame, file, made);
		if (SUCCEEDED(result))
			result = save_frame(file, made, frame->pFrameFirstChild, extra);
		made->lpVtbl->Release(made);
	}
	return result;
}

static void pack_key(x_pack *to, float time, double rate, const float *values, UINT count)
{
	pack_dword(to, (DWORD)(time * rate + 0.5));
	pack_dword(to, count);
	pack(to, values, count * sizeof *values);
}

static HRESULT add_keys(ID3DXFileSaveData *parent, ID3DXKeyframedAnimationSet *set, UINT index, DWORD kind)
{
	const UINT count = kind == KEY_ROTATION ? set->lpVtbl->GetNumRotationKeys(set, index) :
		kind == KEY_SCALE ? set->lpVtbl->GetNumScaleKeys(set, index) : set->lpVtbl->GetNumTranslationKeys(set, index);
	const double rate = FILE_TICKS / set->lpVtbl->GetSourceTicksPerSecond(set);
	x_pack values = {0};
	if (!count)
		return D3D_OK;
	pack_dword(&values, kind);
	pack_dword(&values, count);
	for (UINT key = 0; key < count; ++key) {
		if (kind == KEY_ROTATION) {
			D3DXKEY_QUATERNION one;
			set->lpVtbl->GetRotationKey(set, index, key, &one);
			const float turned[] = {one.Value.w, one.Value.x, one.Value.y, one.Value.z};
			pack_key(&values, one.Time, rate, turned, 4);
		} else {
			D3DXKEY_VECTOR3 one;
			if (kind == KEY_SCALE)
				set->lpVtbl->GetScaleKey(set, index, key, &one);
			else
				set->lpVtbl->GetTranslationKey(set, index, key, &one);
			pack_key(&values, one.Time, rate, &one.Value.x, 3);
		}
	}
	return add_object(NULL, parent, &X_AnimationKey, NULL, &values, NULL);
}

static HRESULT save_keyframed(ID3DXFileSaveObject *file, ID3DXKeyframedAnimationSet *set)
{
	ID3DXFileSaveData *made;
	x_pack values = {0};
	HRESULT result = add_object(file, NULL, &X_AnimationSet, set->lpVtbl->GetName(set), &values, &made);
	if (FAILED(result))
		return result;
	for (UINT index = 0; SUCCEEDED(result) && index < set->lpVtbl->GetNumAnimations(set); ++index) {
		ID3DXFileSaveData *animation;
		const char *name;
		if (FAILED(result = set->lpVtbl->GetAnimationNameByIndex(set, index, &name)) ||
			FAILED(result = add_object(NULL, made, &X_Animation, NULL, &values, &animation)))
			break;
		for (DWORD kind = KEY_ROTATION; SUCCEEDED(result) && kind <= KEY_TRANSLATION; ++kind)
			result = add_keys(animation, set, index, kind);
		if (SUCCEEDED(result))
			result = animation->lpVtbl->AddDataReference(animation, name, NULL);
		animation->lpVtbl->Release(animation);
	}
	made->lpVtbl->Release(made);
	return result;
}

static HRESULT save_compressed(ID3DXFileSaveObject *file, ID3DXCompressedAnimationSet *set)
{
	static const DWORD none;
	x_pack values = {0};
	ID3DXBuffer *data;
	HRESULT result = set->lpVtbl->GetCompressedData(set, &data);
	if (FAILED(result))
		return result;
	const DWORD size = ID3DXBuffer_GetBufferSize(data);
	const float ticks = (float)set->lpVtbl->GetSourceTicksPerSecond(set);
	pack_dword(&values, size);
	pack(&values, &ticks, sizeof ticks);
	pack_dword(&values, set->lpVtbl->GetPlaybackType(set));
	pack_dword(&values, (size + 3) / 4);
	pack(&values, ID3DXBuffer_GetBufferPointer(data), size);
	pack(&values, &none, (4 - size % 4) % 4);
	ID3DXBuffer_Release(data);
	return add_object(file, NULL, &X_CompressedAnimationSet, set->lpVtbl->GetName(set), &values, NULL);
}

static HRESULT save_animations(ID3DXFileSaveObject *file, ID3DXAnimationController *controller)
{
	HRESULT result = D3D_OK;
	for (UINT index = 0; SUCCEEDED(result) && index < controller->lpVtbl->GetNumAnimationSets(controller); ++index) {
		ID3DXAnimationSet *set;
		void *known;
		if (FAILED(result = controller->lpVtbl->GetAnimationSet(controller, index, &set)))
			break;
		if (SUCCEEDED(set->lpVtbl->QueryInterface(set, &IID_ID3DXKeyframedAnimationSet, &known))) {
			result = save_keyframed(file, known);
			set->lpVtbl->Release(set);
		} else if (SUCCEEDED(set->lpVtbl->QueryInterface(set, &IID_ID3DXCompressedAnimationSet, &known))) {
			result = save_compressed(file, known);
			set->lpVtbl->Release(set);
		} else {
			/* A set of the program's own has no keys to write. */
			result = E_FAIL;
		}
		set->lpVtbl->Release(set);
	}
	return result;
}

static HRESULT save_scene(const void *path, D3DXF_FILESAVEOPTIONS kind, DWORD format, const D3DXFRAME *root, ID3DXAnimationController *controller,
	ID3DXSaveUserData *extra)
{
	ID3DXFileSaveObject *object = NULL;
	ID3DXFile *file;
	x_pack values = {0};
	if (!path || !root)
		return D3DERR_INVALIDCALL;
	HRESULT result = create_mesh_file(&file);
	if (FAILED(result))
		return result;
	if (extra)
		result = extra->lpVtbl->RegisterTemplates(extra, file);
	if (SUCCEEDED(result))
		result = file->lpVtbl->CreateSaveObject(file, path, kind, format, &object);
	if (SUCCEEDED(result) && extra)
		result = extra->lpVtbl->SaveTemplates(extra, object);
	if (SUCCEEDED(result) && controller) {
		pack_dword(&values, FILE_TICKS);
		result = add_object(object, NULL, &X_AnimTicksPerSecond, NULL, &values, NULL);
	}
	if (SUCCEEDED(result) && extra)
		result = extra->lpVtbl->AddTopLevelDataObjectsPre(extra, object);
	if (SUCCEEDED(result))
		result = save_frame(object, NULL, root, extra);
	if (SUCCEEDED(result) && controller)
		result = save_animations(object, controller);
	if (SUCCEEDED(result) && extra)
		result = extra->lpVtbl->AddTopLevelDataObjectsPost(extra, object);
	if (SUCCEEDED(result))
		result = object->lpVtbl->Save(object);
	if (object)
		object->lpVtbl->Release(object);
	file->lpVtbl->Release(file);
	return result;
}

HRESULT WINAPI D3DXSaveMeshHierarchyToFileA(const char *path, DWORD format, const D3DXFRAME *root, ID3DXAnimationController *controller,
	ID3DXSaveUserData *extra)
{
	return save_scene(path, D3DXF_FILESAVE_TOFILE, format, root, controller, extra);
}

HRESULT WINAPI D3DXSaveMeshHierarchyToFileW(const WCHAR *path, DWORD format, const D3DXFRAME *root, ID3DXAnimationController *controller,
	ID3DXSaveUserData *extra)
{
	return save_scene(path, D3DXF_FILESAVE_TOWFILE, format, root, controller, extra);
}
