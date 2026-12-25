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

static HRESULT read_declared(loading *own, ID3DXFileData *of, BOOL coded)
{
	x_values *const values = open_kept(own, of);
	D3DVERTEXELEMENT9 list[MAX_FVF_DECL_SIZE];
	UINT stride = 0, count;
	if (!values)
		return D3DXFERR_BADOBJECT;
	if (coded) {
		const DWORD fvf = take_dword(values);
		if (FAILED(D3DXDeclaratorFromFVF(fvf, list)))
			return D3DXFERR_BADVALUE;
		count = D3DXGetDeclLength(list);
		stride = D3DXGetFVFVertexSize(fvf);
	} else {
		count = take_dword(values);
		const DWORD *const from = take_block(values, count, 4 * sizeof *from);
		if (!from || count >= COUNT(list))
			return D3DXFERR_BADVALUE;
		for (UINT index = 0; index < count; ++index) {
			const DWORD *const one = &from[index * 4];
			if (one[0] >= D3DDECLTYPE_UNUSED)
				return D3DXFERR_BADVALUE;
			list[index] = (D3DVERTEXELEMENT9){0, (WORD)stride, (BYTE)one[0], (BYTE)one[1], (BYTE)one[2], (BYTE)one[3]};
			stride += element_size((BYTE)one[0]);
		}
	}
	const DWORD size = take_dword(values);
	const BYTE *const data = take_block(values, size, sizeof(DWORD));
	if (!data || (size_t)size * 4 < (size_t)stride * own->vertices)
		return D3DXFERR_BADVALUE;
	for (UINT index = 0; index < count; ++index)
		if (list[index].Usage != D3DDECLUSAGE_POSITION && list[index].Usage != D3DDECLUSAGE_POSITIONT)
			add_column(own, list[index].Type, list[index].Usage, list[index].UsageIndex, data + list[index].Offset, stride);
	return D3D_OK;
}

/* ---- materials ---- */

typedef struct {
	D3DMATERIAL9 look;
	char *texture;
	ID3DXFileData *effect;
} material;

static HRESULT read_material(ID3DXFileData *of, material *out)
{
	x_values values;
	SIZE_T children = 0;
	HRESULT result = open_values(of, &values);
	if (FAILED(result))
		return result;
	const D3DCOLORVALUE *const face = take_block(&values, 1, sizeof *face);
	const float *const rest = take_block(&values, 7, sizeof *rest);
	if (face && rest) {
		out->look.Diffuse = *face;
		out->look.Power = rest[0];
		out->look.Specular = (D3DCOLORVALUE){rest[1], rest[2], rest[3], 1};
		out->look.Emissive = (D3DCOLORVALUE){rest[4], rest[5], rest[6], 1};
		out->look.Ambient = (D3DCOLORVALUE){0, 0, 0, 1};
	}
	close_values(&values);
	if (!face || !rest)
		return D3DXFERR_BADVALUE;
	of->lpVtbl->GetChildren(of, &children);
	for (SIZE_T index = 0; index < children; ++index) {
		ID3DXFileData *child;
		GUID kind;
		if (FAILED(of->lpVtbl->GetChild(of, index, &child)))
			continue;
		child->lpVtbl->GetType(child, &kind);
		if (IsEqualGUID(&kind, &X_TextureFilename) && !out->texture && SUCCEEDED(open_values(child, &values))) {
			out->texture = copy_text(take_name(&values));
			close_values(&values);
		} else if (IsEqualGUID(&kind, &X_EffectInstance) && !out->effect) {
			out->effect = child;
			child->lpVtbl->AddRef(child);
		}
		child->lpVtbl->Release(child);
	}
	return D3D_OK;
}

/* A block that is filled twice: first only to see how long it is. */
typedef struct {
	BYTE *data;
	size_t size;
} filled;

static void *put_block(filled *to, const void *from, size_t size)
{
	BYTE *const place = to->data ? to->data + to->size : NULL;
	if (place && from)
		memcpy(place, from, size);
	to->size += (size + 7) & ~(size_t)7;
	return place;
}

static char *put_string(filled *to, const char *text)
{
	return put_block(to, text, strlen(text) + 1);
}

/* The defaults of a material without an effect are what the fixed pipeline makes of it. */
static void put_plain_effect(filled *to, const material *of, D3DXEFFECTINSTANCE *out)
{
	static const struct {
		const char *name;
		size_t offset, size;
	} fields[] = {{"Diffuse", offsetof(D3DMATERIAL9, Diffuse), 16}, {"Power", offsetof(D3DMATERIAL9, Power), 4},
		{"Specular", offsetof(D3DMATERIAL9, Specular), 16}, {"Emissive", offsetof(D3DMATERIAL9, Emissive), 16}, {"Ambient", offsetof(D3DMATERIAL9, Ambient), 16}};
	const UINT count = COUNT(fields) + (of->texture ? 1 : 0);
	D3DXEFFECTDEFAULT *const defaults = put_block(to, NULL, count * sizeof *defaults);
	if (out) {
		out->NumDefaults = count;
		out->pDefaults = defaults;
	}
	for (UINT index = 0; index < count; ++index) {
		const BOOL texture = index == COUNT(fields);
		const DWORD size = texture ? (DWORD)strlen(of->texture) + 1 : (DWORD)fields[index].size;
		char *const name = put_string(to, texture ? "Texture0@Name" : fields[index].name);
		void *const value = put_block(to, texture ? (const void *)of->texture : (const BYTE *)&of->look + fields[index].offset, size);
		if (defaults)
			defaults[index] = (D3DXEFFECTDEFAULT){name, texture ? D3DXEDT_STRING : D3DXEDT_FLOATS, size, value};
	}
}

static void put_effect(filled *to, const material *of, D3DXEFFECTINSTANCE *out)
{
	x_values values;
	SIZE_T children = 0;
	UINT used = 0;
	if (!of->effect || FAILED(open_values(of->effect, &values))) {
		put_plain_effect(to, of, out);
		return;
	}
	char *const file = put_string(to, take_name(&values));
	close_values(&values);
	of->effect->lpVtbl->GetChildren(of->effect, &children);
	D3DXEFFECTDEFAULT *const defaults = put_block(to, NULL, children * sizeof *defaults);
	for (SIZE_T index = 0; index < children; ++index) {
		ID3DXFileData *child;
		D3DXEFFECTDEFAULT one = {0};
		const void *value = NULL;
		GUID kind;
		if (FAILED(of->effect->lpVtbl->GetChild(of->effect, index, &child)))
			continue;
		child->lpVtbl->GetType(child, &kind);
		if (SUCCEEDED(open_values(child, &values))) {
			const BOOL text = IsEqualGUID(&kind, &X_EffectParamString), floats = IsEqualGUID(&kind, &X_EffectParamFloats);
			if (text || floats || IsEqualGUID(&kind, &X_EffectParamDWord)) {
				const char *const name = take_name(&values);
				if (text) {
					value = take_name(&values);
					one.NumBytes = (DWORD)strlen(value) + 1;
				} else {
					const DWORD count = floats ? take_dword(&values) : 1;
					value = take_block(&values, count, 4);
					one.NumBytes = count * 4;
				}
				one.Type = text ? D3DXEDT_STRING : floats ? D3DXEDT_FLOATS : D3DXEDT_DWORD;
				if (value) {
					one.pParamName = put_string(to, name);
					one.pValue = put_block(to, value, one.NumBytes);
					if (defaults)
						defaults[used] = one;
					++used;
				}
			}
			close_values(&values);
		}
		child->lpVtbl->Release(child);
	}
	if (out)
		*out = (D3DXEFFECTINSTANCE){file, used, defaults};
}

static HRESULT give_materials(const material *list, DWORD count, loaded_mesh *out)
{
	for (UINT kind = 0; kind < 2; ++kind) {
		filled to = {0};
		HRESULT result;
		for (UINT pass = 0; pass < 2; ++pass) {
			ID3DXBuffer **const buffer = kind ? &out->effects : &out->materials;
			if (pass && FAILED(result = D3DXCreateBuffer((DWORD)to.size, buffer)))
				return result;
			to = (filled){pass ? ID3DXBuffer_GetBufferPointer(*buffer) : NULL, 0};
			if (kind) {
				D3DXEFFECTINSTANCE *const instances = put_block(&to, NULL, count * sizeof *instances);
				for (DWORD index = 0; index < count; ++index)
					put_effect(&to, &list[index], instances ? &instances[index] : NULL);
				continue;
			}
			D3DXMATERIAL *const materials = put_block(&to, NULL, count * sizeof *materials);
			for (DWORD index = 0; index < count; ++index) {
				char *const texture = list[index].texture ? put_string(&to, list[index].texture) : NULL;
				if (materials)
					materials[index] = (D3DXMATERIAL){list[index].look, texture};
			}
		}
	}
	out->material_count = count;
	return D3D_OK;
}

static HRESULT read_materials(loading *own, ID3DXFileData *of, loaded_mesh *out)
{
	x_values values;
	SIZE_T children = 0;
	DWORD made = 0;
	HRESULT result = open_values(of, &values);
	if (FAILED(result))
		return result;
	const DWORD count = take_dword(&values), given = take_dword(&values);
	const DWORD *const faces = take_block(&values, given, sizeof *faces);
	/* Faces past those that the list has are of the last material it names. */
	for (DWORD triangle = 0; faces && given && triangle < own->triangles; ++triangle) {
		const DWORD own_material = faces[MIN(own->face_of[triangle], given - 1)];
		own->attributes[triangle] = own_material < count ? own_material : 0;
	}
	close_values(&values);
	if (!faces || out->materials)
		return D3DXFERR_BADVALUE;
	of->lpVtbl->GetChildren(of, &children);
	material *const list = ALLOC(MAX(children, 1) * sizeof *list);
	if (!list)
		return E_OUTOFMEMORY;
	for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
		ID3DXFileData *child;
		GUID kind;
		if (FAILED(result = of->lpVtbl->GetChild(of, index, &child)))
			break;
		child->lpVtbl->GetType(child, &kind);
		if (IsEqualGUID(&kind, &X_Material))
			result = made < count ? read_material(child, &list[made++]) : D3DXFERR_BADVALUE;
		child->lpVtbl->Release(child);
	}
	if (SUCCEEDED(result) && made != count)
		result = D3DXFERR_BADVALUE;
	if (SUCCEEDED(result) && count)
		result = give_materials(list, count, out);
	for (DWORD index = 0; index < made; ++index) {
		FREE(list[index].texture);
		if (list[index].effect)
			list[index].effect->lpVtbl->Release(list[index].effect);
	}
	FREE(list);
	return result;
}

/* ---- bones ---- */

static HRESULT read_bone(ID3DXFileData *of, DWORD index, DWORD vertices, ID3DXSkinInfo *skin)
{
	x_values values;
	HRESULT result = open_values(of, &values);
	if (FAILED(result))
		return result;
	const char *const name = take_name(&values);
	const DWORD count = take_dword(&values);
	const DWORD *const list = take_block(&values, count, sizeof *list);
	const float *const weights = take_block(&values, count, sizeof *weights);
	const D3DXMATRIX *const offset = take_block(&values, 1, sizeof *offset);
	result = offset ? D3D_OK : D3DXFERR_BADVALUE;
	for (DWORD entry = 0; SUCCEEDED(result) && entry < count; ++entry)
		if (list[entry] >= vertices)
			result = D3DXFERR_BADVALUE;
	if (SUCCEEDED(result))
		result = skin->lpVtbl->SetBoneName(skin, index, name);
	if (SUCCEEDED(result))
		result = skin->lpVtbl->SetBoneInfluence(skin, index, count, list, weights);
	if (SUCCEEDED(result)) {
		D3DXMATRIX own;
		memcpy(&own, offset, sizeof own);
		result = skin->lpVtbl->SetBoneOffsetMatrix(skin, index, &own);
	}
	close_values(&values);
	return result;
}

static HRESULT read_bones(ID3DXFileData *of, DWORD vertices, ID3DXSkinInfo **out)
{
	SIZE_T children = 0;
	HRESULT result = D3D_OK;
	of->lpVtbl->GetChildren(of, &children);
	/* Counting the bones needs no word of the header, which some files get wrong. */
	for (UINT pass = 0; SUCCEEDED(result) && pass < 2; ++pass) {
		DWORD bones = 0;
		for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
			ID3DXFileData *child;
			GUID kind;
			if (FAILED(result = of->lpVtbl->GetChild(of, index, &child)))
				break;
			child->lpVtbl->GetType(child, &kind);
			if (IsEqualGUID(&kind, &X_SkinWeights)) {
				if (pass)
					result = read_bone(child, bones, vertices, *out);
				++bones;
			}
			child->lpVtbl->Release(child);
		}
		if (SUCCEEDED(result) && !pass && !bones)
			return D3D_OK;
		if (SUCCEEDED(result) && !pass)
			result = D3DXCreateSkinInfoFVF(vertices, D3DFVF_XYZ, bones, out);
	}
	return result;
}

/* ---- putting it together ---- */

/* Vertices whose corners have different normals part into one for each. */
static HRESULT split_vertices(loading *own)
{
	const DWORD corners = own->triangles * 3;
	DWORD *const next = ALLOC((size_t)(own->vertices + corners) * sizeof *next);
	own->origins = ALLOC((size_t)(own->vertices + corners) * sizeof *own->origins);
	own->origin_normals = ALLOC((size_t)(own->vertices + corners) * sizeof *own->origin_normals);
	if (!next || !own->origins || !own->origin_normals) {
		FREE(next);
		return E_OUTOFMEMORY;
	}
	own->new_vertices = own->vertices;
	for (DWORD vertex = 0; vertex < own->vertices; ++vertex) {
		own->origins[vertex] = vertex;
		own->origin_normals[vertex] = next[vertex] = NOWHERE;
	}
	for (DWORD corner = 0; own->normal_of && corner < corners; ++corner) {
		const DWORD normal = own->normal_of[corner];
		DWORD at = own->indices[corner], last = at;
		while (at != NOWHERE && own->origin_normals[at] != NOWHERE && own->origin_normals[at] != normal &&
			memcmp(&own->normals[own->origin_normals[at]], &own->normals[normal], sizeof *own->normals)) {
			last = at;
			at = next[at];
		}
		if (at == NOWHERE) {
			at = next[last] = own->new_vertices++;
			own->origins[at] = own->indices[corner];
			own->origin_normals[at] = NOWHERE;
			next[at] = NOWHERE;
		}
		if (own->origin_normals[at] == NOWHERE)
			own->origin_normals[at] = normal;
		own->indices[corner] = at;
	}
	FREE(next);
	return D3D_OK;
}

static HRESULT fill_mesh(const loading *own, ID3DXMesh *mesh, const D3DVERTEXELEMENT9 *declaration)
{
	const DWORD size = mesh->lpVtbl->GetNumBytesPerVertex(mesh);
	DWORD *attributes;
	BYTE *to;
	HRESULT result = write_indices((ID3DXBaseMesh *)mesh, own->indices);
	if (FAILED(result) || FAILED(result = mesh->lpVtbl->LockAttributeBuffer(mesh, 0, &attributes)))
		return result;
	memcpy(attributes, own->attributes, own->triangles * sizeof *attributes);
	mesh->lpVtbl->UnlockAttributeBuffer(mesh);
	if (FAILED(result = mesh->lpVtbl->LockVertexBuffer(mesh, 0, (void **)&to)))
		return result;
	const D3DVERTEXELEMENT9 *const first = declaration + (own->normals ? 2 : 1);
	for (DWORD vertex = 0; vertex < own->new_vertices; ++vertex, to += size) {
		static const D3DXVECTOR3 none;
		const DWORD from = own->origins[vertex], normal = own->origin_normals[vertex];
		memcpy(to, &own->places[from], sizeof *own->places);
		if (own->normals)
			memcpy(to + declaration[1].Offset, normal == NOWHERE ? &none : &own->normals[normal], sizeof none);
		for (UINT index = 0; index < own->column_count; ++index)
			memcpy(to + first[index].Offset, own->columns[index].data + (size_t)from * own->columns[index].stride, element_size(first[index].Type));
	}
	return mesh->lpVtbl->UnlockVertexBuffer(mesh);
}

/* Edges join by the vertices of the file, not by the copies made of them. */
static HRESULT give_adjacency(const loading *own, loaded_mesh *out)
{
	DWORD *const points = ALLOC(own->new_vertices * sizeof *points);
	HRESULT result = points ? D3DXCreateBuffer(own->triangles * 3 * sizeof(DWORD), &out->adjacency) : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && own->adjacency) {
		memcpy(ID3DXBuffer_GetBufferPointer(out->adjacency), own->adjacency, own->triangles * 3 * sizeof(DWORD));
	} else if (SUCCEEDED(result)) {
		for (DWORD vertex = 0; vertex < own->new_vertices; ++vertex) {
			const DWORD from = own->origins[vertex];
			points[vertex] = own->points && own->points[from] < own->vertices ? own->points[from] : from;
		}
		result = join_faces(own->indices, own->triangles, MAX(own->new_vertices, own->vertices), points, ID3DXBuffer_GetBufferPointer(out->adjacency));
	}
	FREE(points);
	return result;
}

void free_loaded(loaded_mesh *own)
{
	if (own->adjacency)
		ID3DXBuffer_Release(own->adjacency);
	if (own->materials)
		ID3DXBuffer_Release(own->materials);
	if (own->effects)
		ID3DXBuffer_Release(own->effects);
	if (own->skin)
		own->skin->lpVtbl->Release(own->skin);
	if (own->mesh)
		own->mesh->lpVtbl->Release(own->mesh);
	memset(own, 0, sizeof *own);
}

static HRESULT read_part(loading *own, ID3DXFileData *child, loaded_mesh *out)
{
	GUID kind;
	x_values *values;
	child->lpVtbl->GetType(child, &kind);
	if (IsEqualGUID(&kind, &X_MeshNormals))
		return read_normals(own, child);
	if (IsEqualGUID(&kind, &X_MeshTextureCoords))
		return read_texture(own, child);
	if (IsEqualGUID(&kind, &X_MeshVertexColors))
		return read_colors(own, child);
	if (IsEqualGUID(&kind, &X_MeshMaterialList))
		return read_materials(own, child, out);
	if (IsEqualGUID(&kind, &X_DeclData))
		return read_declared(own, child, FALSE);
	if (IsEqualGUID(&kind, &X_FVFData))
		return read_declared(own, child, TRUE);
	if (IsEqualGUID(&kind, &X_VertexDuplicationIndices)) {
		if (!(values = open_kept(own, child)))
			return D3DXFERR_BADOBJECT;
		const DWORD count = take_dword(values);
		take_dword(values);
		own->points = count == own->vertices ? take_block(values, count, sizeof(DWORD)) : NULL;
	} else if (IsEqualGUID(&kind, &X_FaceAdjacency)) {
		if (!(values = open_kept(own, child)))
			return D3DXFERR_BADOBJECT;
		const DWORD count = take_dword(values);
		own->adjacency = own->triangles == own->faces && count == own->faces * 3 ? take_block(values, count, sizeof(DWORD)) : NULL;
	}
	return D3D_OK;
}

HRESULT load_mesh_object(ID3DXFileData *of, DWORD flags, IDirect3DDevice9 *device, BOOL skins, loaded_mesh *out)
{
	static const D3DVERTEXELEMENT9 end = D3DDECL_END();
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}};
	loading own = {0};
	SIZE_T children = 0;
	UINT count = 1;
	WORD offset = 12;
	GUID kind;
	memset(out, 0, sizeof *out);
	if (!of || !device)
		return D3DERR_INVALIDCALL;
	of->lpVtbl->GetType(of, &kind);
	if (!IsEqualGUID(&kind, &X_Mesh))
		return E_FAIL;
	HRESULT result = read_places(&own, of);
	of->lpVtbl->GetChildren(of, &children);
	for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
		ID3DXFileData *child;
		if (FAILED(result = of->lpVtbl->GetChild(of, index, &child)))
			break;
		result = read_part(&own, child, out);
		child->lpVtbl->Release(child);
	}
	if (SUCCEEDED(result) && skins)
		result = read_bones(of, own.vertices, &out->skin);
	if (SUCCEEDED(result))
		result = split_vertices(&own);
	if (SUCCEEDED(result)) {
		if (own.normals) {
			UINT kept = 0;
			declaration[count++] = (D3DVERTEXELEMENT9){0, offset, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0};
			offset += 12;
			/* The normals of the faces count before those of the declared data. */
			for (UINT index = 0; index < own.column_count; ++index)
				if (own.columns[index].element.Usage != D3DDECLUSAGE_NORMAL || own.columns[index].element.UsageIndex)
					own.columns[kept++] = own.columns[index];
			own.column_count = kept;
		}
		for (UINT index = 0; index < own.column_count; ++index) {
			declaration[count] = own.columns[index].element;
			declaration[count++].Offset = offset;
			offset += (WORD)element_size(own.columns[index].element.Type);
		}
		declaration[count] = end;
		result = D3DXCreateMesh(own.triangles, own.new_vertices, (flags & 0x1ffff) | (own.new_vertices > 0xffff ? D3DXMESH_32BIT : 0), declaration, device,
			&out->mesh);
	}
	if (SUCCEEDED(result))
		result = fill_mesh(&own, out->mesh, declaration);
	if (SUCCEEDED(result))
		result = give_adjacency(&own, out);
	if (SUCCEEDED(result) && out->skin) {
		result = out->skin->lpVtbl->SetDeclaration(out->skin, declaration);
		if (SUCCEEDED(result) && own.new_vertices != own.vertices)
			result = out->skin->lpVtbl->Remap(out->skin, own.new_vertices, own.origins);
	}
	end_loading(&own);
	if (FAILED(result))
		free_loaded(out);
	return result;
}

/* Hands over what the caller wants; the rest goes. */
static HRESULT hand_over(loaded_mesh *own, ID3DXBuffer **adjacency, ID3DXBuffer **materials, ID3DXBuffer **effects, DWORD *count, ID3DXSkinInfo **skin,
	ID3DXMesh **mesh)
{
#define HAND(to, field) do { if (to) { *(to) = own->field; own->field = NULL; } } while (0)
	if (count)
		*count = own->material_count;
	HAND(adjacency, adjacency);
	HAND(materials, materials);
	HAND(effects, effects);
	HAND(skin, skin);
	HAND(mesh, mesh);
#undef HAND
	free_loaded(own);
	return D3D_OK;
}

HRESULT WINAPI D3DXLoadSkinMeshFromXof(ID3DXFileData *of, DWORD flags, IDirect3DDevice9 *device, ID3DXBuffer **adjacency, ID3DXBuffer **materials,
	ID3DXBuffer **effects, DWORD *count, ID3DXSkinInfo **skin, ID3DXMesh **mesh)
{
	loaded_mesh own;
	if (!mesh)
		return D3DERR_INVALIDCALL;
	const HRESULT result = load_mesh_object(of, flags, device, skin != NULL, &own);
	return FAILED(result) ? result : hand_over(&own, adjacency, materials, effects, count, skin, mesh);
}

HRESULT WINAPI D3DXLoadMeshFromXof(ID3DXFileData *of, DWORD flags, IDirect3DDevice9 *device, ID3DXBuffer **adjacency, ID3DXBuffer **materials,
	ID3DXBuffer **effects, DWORD *count, ID3DXMesh **mesh)
{
	return D3DXLoadSkinMeshFromXof(of, flags, device, adjacency, materials, effects, count, NULL, mesh);
}

/* ---- all the meshes of a file as one ---- */

typedef struct {
	loaded_mesh *list;
	D3DXMATRIX *places;
	UINT count, room;
} mesh_set;

static HRESULT collect(ID3DXFileData *of, const D3DXMATRIX *place, DWORD flags, IDirect3DDevice9 *device, UINT depth, mesh_set *to)
{
	D3DXMATRIX own = *place;
	SIZE_T children = 0;
	HRESULT result = D3D_OK;
	GUID kind;
	of->lpVtbl->GetType(of, &kind);
	if (IsEqualGUID(&kind, &X_Mesh)) {
		if (to->count == to->room) {
			const UINT wanted = MAX(to->room * 2, 8);
			loaded_mesh *const list = grow(to->list, wanted * sizeof *list);
			if (list)
				to->list = list;
			D3DXMATRIX *const places = grow(to->places, wanted * sizeof *places);
			if (places)
				to->places = places;
			if (!list || !places)
				return E_OUTOFMEMORY;
			to->room = wanted;
		}
		memcpy(&to->places[to->count], &own, sizeof own);
		result = load_mesh_object(of, flags, device, FALSE, &to->list[to->count]);
		/* A mesh without anything in it does not keep the others from the program. */
		if (SUCCEEDED(result))
			++to->count;
		return result == D3DXERR_LOADEDMESHASNODATA ? D3D_OK : result;
	}
	if (!IsEqualGUID(&kind, &X_Frame) || depth > 200)
		return D3D_OK;
	of->lpVtbl->GetChildren(of, &children);
	for (UINT pass = 0; pass < 2; ++pass)
		for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
			ID3DXFileData *child;
			x_values values;
			if (FAILED(of->lpVtbl->GetChild(of, index, &child)))
				continue;
			child->lpVtbl->GetType(child, &kind);
			if (!pass && IsEqualGUID(&kind, &X_FrameTransformMatrix) && SUCCEEDED(open_values(child, &values))) {
				const void *const from = take_block(&values, 1, sizeof own);
				if (from) {
					D3DXMATRIX step;
					memcpy(&step, from, sizeof step);
					D3DXMatrixMultiply(&own, &step, place);
				}
				close_values(&values);
			} else if (pass) {
				result = collect(child, &own, flags, device, depth + 1, to);
			}
			child->lpVtbl->Release(child);
		}
	return result;
}

/* The buffers of materials point into themselves: the copies move with the pointers. */
static void *moved(void *pointer, const void *from, size_t size, BYTE *to)
{
	const size_t offset = (size_t)((const BYTE *)pointer - (const BYTE *)from);
	return pointer && offset < size ? to + offset : NULL;
}

static HRESULT join_buffers(const mesh_set *set, BOOL effects, DWORD total, ID3DXBuffer **out)
{
	const size_t entry = effects ? sizeof(D3DXEFFECTINSTANCE) : sizeof(D3DXMATERIAL);
	size_t size = (total * entry + 7) & ~(size_t)7, at = size;
	DWORD made = 0;
	for (UINT index = 0; index < set->count; ++index) {
		ID3DXBuffer *const from = effects ? set->list[index].effects : set->list[index].materials;
		size += from ? (ID3DXBuffer_GetBufferSize(from) + 7) & ~7u : 0;
	}
	const HRESULT result = D3DXCreateBuffer((DWORD)size, out);
	if (FAILED(result))
		return result;
	BYTE *const start = ID3DXBuffer_GetBufferPointer(*out);
	for (UINT index = 0; index < set->count; ++index) {
		ID3DXBuffer *const from = effects ? set->list[index].effects : set->list[index].materials;
		if (!from)
			continue;
		const void *const old = ID3DXBuffer_GetBufferPointer(from);
		const DWORD length = ID3DXBuffer_GetBufferSize(from);
		memcpy(start + at, old, length);
		for (DWORD each = 0; each < set->list[index].material_count; ++each, ++made) {
			if (!effects) {
				D3DXMATERIAL *const own = &((D3DXMATERIAL *)start)[made];
				*own = ((const D3DXMATERIAL *)old)[each];
				own->pTextureFilename = moved(own->pTextureFilename, old, length, start + at);
				continue;
			}
			D3DXEFFECTINSTANCE *const own = &((D3DXEFFECTINSTANCE *)start)[made];
			*own = ((const D3DXEFFECTINSTANCE *)old)[each];
			own->pEffectFilename = moved(own->pEffectFilename, old, length, start + at);
			own->pDefaults = moved(own->pDefaults, old, length, start + at);
			for (DWORD value = 0; own->pDefaults && value < own->NumDefaults; ++value) {
				own->pDefaults[value].pParamName = moved(own->pDefaults[value].pParamName, old, length, start + at);
				own->pDefaults[value].pValue = moved(own->pDefaults[value].pValue, old, length, start + at);
			}
		}
		at += (length + 7) & ~7u;
	}
	return D3D_OK;
}

static HRESULT join_set(const mesh_set *set, DWORD flags, IDirect3DDevice9 *device, loaded_mesh *out)
{
	D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE];
	ID3DXMesh **const meshes = ALLOC(set->count * sizeof *meshes);
	DWORD *attributes, materials = 0, faces = 0;
	if (!meshes)
		return E_OUTOFMEMORY;
	/* The joined mesh has the values of the one with the most. */
	UINT richest = 0;
	for (UINT index = 0; index < set->count; ++index) {
		meshes[index] = set->list[index].mesh;
		if (meshes[index]->lpVtbl->GetNumBytesPerVertex(meshes[index]) > set->list[richest].mesh->lpVtbl->GetNumBytesPerVertex(set->list[richest].mesh))
			richest = index;
		materials += set->list[index].material_count;
		faces += meshes[index]->lpVtbl->GetNumFaces(meshes[index]);
	}
	meshes[richest]->lpVtbl->GetDeclaration(meshes[richest], declaration);
	HRESULT result = D3DXConcatenateMeshes(meshes, set->count, flags & 0x1ffff, set->places, NULL, declaration, device, &out->mesh);
	FREE(meshes);
	if (SUCCEEDED(result) && materials && SUCCEEDED(result = join_buffers(set, FALSE, materials, &out->materials)))
		result = join_buffers(set, TRUE, materials, &out->effects);
	out->material_count = materials;
	if (SUCCEEDED(result))
		result = D3DXCreateBuffer(faces * 3 * sizeof(DWORD), &out->adjacency);
	if (SUCCEEDED(result) && SUCCEEDED(result = out->mesh->lpVtbl->LockAttributeBuffer(out->mesh, 0, &attributes))) {
		DWORD *const adjacency = ID3DXBuffer_GetBufferPointer(out->adjacency);
		DWORD face_at = 0, material_at = 0;
		for (UINT index = 0; index < set->count; ++index) {
			const loaded_mesh *const own = &set->list[index];
			const DWORD count = own->mesh->lpVtbl->GetNumFaces(own->mesh);
			const DWORD *const from = ID3DXBuffer_GetBufferPointer(own->adjacency);
			DWORD *old;
			for (DWORD edge = 0; edge < count * 3; ++edge)
				adjacency[face_at * 3 + edge] = from[edge] < count ? from[edge] + face_at : NOWHERE;
			if (SUCCEEDED(own->mesh->lpVtbl->LockAttributeBuffer(own->mesh, D3DLOCK_READONLY, &old))) {
				for (DWORD face = 0; face < count; ++face)
					attributes[face_at + face] = old[face] + material_at;
				own->mesh->lpVtbl->UnlockAttributeBuffer(own->mesh);
			}
			face_at += count;
			material_at += own->material_count;
		}
		out->mesh->lpVtbl->UnlockAttributeBuffer(out->mesh);
	}
	if (FAILED(result))
		free_loaded(out);
	return result;
}

static HRESULT load_file(const void *source, D3DXF_FILELOADOPTIONS kind, DWORD flags, IDirect3DDevice9 *device, ID3DXBuffer **adjacency,
	ID3DXBuffer **materials, ID3DXBuffer **effects, DWORD *count, ID3DXMesh **mesh)
{
	ID3DXFileEnumObject *all;
	loaded_mesh own = {0};
	mesh_set set = {0};
	D3DXMATRIX still;
	SIZE_T children = 0;
	if (!source || !device || !mesh)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_mesh_file(source, kind, &all);
	if (FAILED(result))
		return result;
	D3DXMatrixIdentity(&still);
	all->lpVtbl->GetChildren(all, &children);
	for (SIZE_T index = 0; SUCCEEDED(result) && index < children; ++index) {
		ID3DXFileData *child;
		if (FAILED(result = all->lpVtbl->GetChild(all, index, &child)))
			break;
		result = collect(child, &still, flags, device, 0, &set);
		child->lpVtbl->Release(child);
	}
	all->lpVtbl->Release(all);
	if (SUCCEEDED(result) && !set.count)
		result = D3DXERR_LOADEDMESHASNODATA;
	if (SUCCEEDED(result) && set.count == 1 && D3DXMatrixIsIdentity(&set.places[0])) {
		own = set.list[0];
		set.count = 0;
	} else if (SUCCEEDED(result)) {
		result = join_set(&set, flags, device, &own);
	}
	while (set.count)
		free_loaded(&set.list[--set.count]);
	FREE(set.list);
	FREE(set.places);
	return FAILED(result) ? result : hand_over(&own, adjacency, materials, effects, count, NULL, mesh);
}

HRESULT WINAPI D3DXLoadMeshFromXA(const char *path, DWORD flags, IDirect3DDevice9 *device, ID3DXBuffer **adjacency, ID3DXBuffer **materials,
	ID3DXBuffer **effects, DWORD *count, ID3DXMesh **mesh)
{
	return load_file(path, D3DXF_FILELOAD_FROMFILE, flags, device, adjacency, materials, effects, count, mesh);
}

HRESULT WINAPI D3DXLoadMeshFromXW(const WCHAR *path, DWORD flags, IDirect3DDevice9 *device, ID3DXBuffer **adjacency, ID3DXBuffer **materials,
	ID3DXBuffer **effects, DWORD *count, ID3DXMesh **mesh)
{
	return load_file(path, D3DXF_FILELOAD_FROMWFILE, flags, device, adjacency, materials, effects, count, mesh);
}

HRESULT WINAPI D3DXLoadMeshFromXInMemory(const void *data, DWORD size, DWORD flags, IDirect3DDevice9 *device, ID3DXBuffer **adjacency,
	ID3DXBuffer **materials, ID3DXBuffer **effects, DWORD *count, ID3DXMesh **mesh)
{
	const D3DXF_FILELOADMEMORY from = {data, size};
	return data && size ? load_file(&from, D3DXF_FILELOAD_FROMMEMORY, flags, device, adjacency, materials, effects, count, mesh) : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXLoadMeshFromXResource(HMODULE module, const char *name, const char *type, DWORD flags, IDirect3DDevice9 *device,
	ID3DXBuffer **adjacency, ID3DXBuffer **materials, ID3DXBuffer **effects, DWORD *count, ID3DXMesh **mesh)
{
	const D3DXF_FILELOADRESOURCE from = {module, name, type};
	return load_file(&from, D3DXF_FILELOAD_FROMRESOURCE, flags, device, adjacency, materials, effects, count, mesh);
}
