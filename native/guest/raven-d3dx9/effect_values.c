/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What effects and effect compilers have in common: finding parameters, and reading and writing their values. */
#include "effect.h"

/* ---- handles ---- */

static BOOL marked(D3DXHANDLE handle, const char *mark)
{
	return handle && !strncmp(handle, mark, MARK_SIZE);
}

parameter *child_named(parameter *list, UINT count, const char *name)
{
	const size_t length = strcspn(name, ".[@");
	for (UINT index = 0; index < count; ++index) {
		parameter *own = &list[index];
		if (!own->name || strncmp(own->name, name, length) || own->name[length])
			continue;
		name += length;
		if (*name == '[') {
			UINT element = 0;
			for (++name; *name >= '0' && *name <= '9'; ++name)
				element = element * 10 + (*name - '0');
			if (*name++ != ']' || element >= own->elements)
				return NULL;
			own = &own->children[element];
		}
		if (*name == '.')
			return own->elements ? NULL : child_named(own->children, own->members, name + 1);
		if (*name == '@')
			return child_named(own->annotations, own->annotation_count, name + 1);
		return *name ? NULL : own;
	}
	return NULL;
}

parameter *find_parameter(const effect *self, D3DXHANDLE handle)
{
	if (marked(handle, parameter_mark))
		return (parameter *)(uintptr_t)handle;
	return handle ? child_named(self->parameters, self->parameter_count, handle) : NULL;
}

effect_technique *find_technique(const effect *self, D3DXHANDLE handle)
{
	if (marked(handle, technique_mark))
		return (effect_technique *)(uintptr_t)handle;
	for (UINT index = 0; handle && index < self->technique_count; ++index)
		if (self->techniques[index].name && !strcmp(self->techniques[index].name, handle))
			return &self->techniques[index];
	return NULL;
}

effect_pass *find_pass(const effect *self, D3DXHANDLE handle)
{
	(void)self;
	return marked(handle, pass_mark) ? (effect_pass *)(uintptr_t)handle : NULL;
}

static BOOL annotations_of(const effect *self, D3DXHANDLE handle, parameter **list, UINT *count)
{
	const effect_technique *const technique = find_technique(self, handle);
	const effect_pass *const pass = find_pass(self, handle);
	const parameter *const own = technique || pass ? NULL : find_parameter(self, handle);
	*list = technique ? technique->annotations : pass ? pass->annotations : own ? own->annotations : NULL;
	*count = technique ? technique->annotation_count : pass ? pass->annotation_count : own ? own->annotation_count : 0;
	return *list != NULL;
}

#define SELF(iface) ((effect *)(iface))
#define HANDLE(own) ((D3DXHANDLE)(const void *)(own))

/* ---- descriptions ---- */

static ULONG WINAPI base_add(ID3DXBaseEffect *iface)
{
	return InterlockedIncrement(&SELF(iface)->references);
}

static HRESULT WINAPI base_query(ID3DXBaseEffect *iface, REFIID riid, void **out)
{
	const BOOL compiles = SELF(iface)->text != NULL;
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, compiles ? &IID_ID3DXEffectCompiler : &IID_ID3DXEffect) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	base_add(iface);
	return S_OK;
}

static ULONG WINAPI base_release(ID3DXBaseEffect *iface)
{
	const ULONG left = InterlockedDecrement(&SELF(iface)->references);
	if (!left)
		base_free(SELF(iface));
	return left;
}

static HRESULT WINAPI base_desc(ID3DXBaseEffect *iface, D3DXEFFECT_DESC *out)
{
	const effect *const self = SELF(iface);
	if (!out)
		return D3DERR_INVALIDCALL;
	out->Creator = "D3DX Effect Compiler";
	out->Functions = 0;
	out->Parameters = self->parameter_count;
	out->Techniques = self->technique_count;
	return D3D_OK;
}

static HRESULT WINAPI base_parameter_desc(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXPARAMETER_DESC *out)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	if (!own || !out)
		return D3DERR_INVALIDCALL;
	out->Name = own->name;
	out->Semantic = own->semantic;
	out->Class = own->class;
	out->Type = own->type;
	out->Rows = own->rows;
	out->Columns = own->columns;
	out->Elements = own->elements;
	out->Annotations = own->annotation_count;
	out->StructMembers = own->members;
	out->Flags = own->flags;
	out->Bytes = own->bytes;
	return D3D_OK;
}

static HRESULT WINAPI base_technique_desc(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXTECHNIQUE_DESC *out)
{
	const effect *const self = SELF(iface);
	const effect_technique *const own = handle ? find_technique(self, handle) : self->techniques;
	if (!own || !out)
		return D3DERR_INVALIDCALL;
	out->Name = own->name;
	out->Passes = own->pass_count;
	out->Annotations = own->annotation_count;
	return D3D_OK;
}

static HRESULT WINAPI base_pass_desc(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXPASS_DESC *out)
{
	const effect *const self = SELF(iface);
	const effect_pass *const own = find_pass(self, handle);
	if (!own || !out)
		return D3DERR_INVALIDCALL;
	out->Name = own->name;
	out->Annotations = own->annotation_count;
	out->pVertexShaderFunction = pass_shader(self, own, D3DXPT_VERTEXSHADER);
	out->pPixelShaderFunction = pass_shader(self, own, D3DXPT_PIXELSHADER);
	return D3D_OK;
}

/* A compiled effect holds no functions but those its passes use, which have no names. */
static HRESULT WINAPI base_function_desc(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXFUNCTION_DESC *out)
{
	(void)iface;
	(void)handle;
	(void)out;
	return D3DERR_INVALIDCALL;
}

static D3DXHANDLE WINAPI base_function(ID3DXBaseEffect *iface, UINT index)
{
	(void)iface;
	(void)index;
	return NULL;
}

static D3DXHANDLE WINAPI base_function_by_name(ID3DXBaseEffect *iface, const char *name)
{
	/* The compiler takes the name of a function for the function. */
	return SELF(iface)->text ? name : NULL;
}

static D3DXHANDLE WINAPI base_parameter(ID3DXBaseEffect *iface, D3DXHANDLE handle, UINT index)
{
	const effect *const self = SELF(iface);
	const parameter *const parent = find_parameter(self, handle);
	if (!handle)
		return index < self->parameter_count ? HANDLE(&self->parameters[index]) : NULL;
	return parent && !parent->elements && index < parent->members ? HANDLE(&parent->children[index]) : NULL;
}

static D3DXHANDLE WINAPI base_parameter_by_name(ID3DXBaseEffect *iface, D3DXHANDLE handle, const char *name)
{
	const effect *const self = SELF(iface);
	const parameter *const parent = find_parameter(self, handle);
	if (!name)
		return HANDLE(parent);
	if (!handle)
		return HANDLE(child_named(self->parameters, self->parameter_count, name));
	return parent && !parent->elements ? HANDLE(child_named(parent->children, parent->members, name)) : NULL;
}

static D3DXHANDLE WINAPI base_parameter_by_semantic(ID3DXBaseEffect *iface, D3DXHANDLE handle, const char *semantic)
{
	const effect *const self = SELF(iface);
	const parameter *const parent = find_parameter(self, handle);
	const parameter *const list = handle ? parent && !parent->elements ? parent->children : NULL : self->parameters;
	const UINT count = handle ? parent ? parent->members : 0 : self->parameter_count;
	for (UINT index = 0; list && index < count; ++index)
		if (semantic ? list[index].semantic && !lstrcmpiA(list[index].semantic, semantic) : !list[index].semantic)
			return HANDLE(&list[index]);
	return NULL;
}

static D3DXHANDLE WINAPI base_element(ID3DXBaseEffect *iface, D3DXHANDLE handle, UINT index)
{
	const effect *const self = SELF(iface);
	const parameter *const own = find_parameter(self, handle);
	if (!handle)
		return index < self->parameter_count ? HANDLE(&self->parameters[index]) : NULL;
	if (!own)
		return NULL;
	return own->elements ? index < own->elements ? HANDLE(&own->children[index]) : NULL : index ? NULL : HANDLE(own);
}

static D3DXHANDLE WINAPI base_technique(ID3DXBaseEffect *iface, UINT index)
{
	const effect *const self = SELF(iface);
	return index < self->technique_count ? HANDLE(&self->techniques[index]) : NULL;
}

static D3DXHANDLE WINAPI base_technique_by_name(ID3DXBaseEffect *iface, const char *name)
{
	return HANDLE(find_technique(SELF(iface), name));
}

static D3DXHANDLE WINAPI base_pass(ID3DXBaseEffect *iface, D3DXHANDLE handle, UINT index)
{
	const effect_technique *const own = find_technique(SELF(iface), handle);
	return own && index < own->pass_count ? HANDLE(&own->passes[index]) : NULL;
}

static D3DXHANDLE WINAPI base_pass_by_name(ID3DXBaseEffect *iface, D3DXHANDLE handle, const char *name)
{
	const effect_technique *const own = find_technique(SELF(iface), handle);
	for (UINT index = 0; own && name && index < own->pass_count; ++index)
		if (own->passes[index].name && !strcmp(own->passes[index].name, name))
			return HANDLE(&own->passes[index]);
	return NULL;
}

static D3DXHANDLE WINAPI base_annotation(ID3DXBaseEffect *iface, D3DXHANDLE handle, UINT index)
{
	parameter *list;
	UINT count;
	return annotations_of(SELF(iface), handle, &list, &count) && index < count ? HANDLE(&list[index]) : NULL;
}

static D3DXHANDLE WINAPI base_annotation_by_name(ID3DXBaseEffect *iface, D3DXHANDLE handle, const char *name)
{
	parameter *list;
	UINT count;
	return name && annotations_of(SELF(iface), handle, &list, &count) ? HANDLE(child_named(list, count, name)) : NULL;
}

/* ---- values ---- */

/* Where a new value goes: the parameter itself, or its place in the block that is being recorded, which starts as the parameter is. */
void *writable(effect *self, parameter *target)
{
	if (!self->recording) {
		if (target->top->block)
			target->top->block->changed = next_change();
		return target->data;
	}
	for (block_entry *each = self->recording->entries; each; each = each->next)
		if (each->target == target)
			return each->data;
	block_entry *const own = ALLOC(sizeof *own + MAX(target->bytes, sizeof(void *)));
	if (!own)
		return NULL;
	keep_value(target, own->data, target->data);
	own->target = target;
	block_entry **last = &self->recording->entries;
	while (*last)
		last = &(*last)->next;
	*last = own;
	return own->data;
}

static BOOL is_numeric(const parameter *own)
{
	return own->class <= D3DXPC_MATRIX_COLUMNS;
}

static BOOL is_matrix(const parameter *own)
{
	return own->class == D3DXPC_MATRIX_ROWS || own->class == D3DXPC_MATRIX_COLUMNS;
}

static HRESULT WINAPI base_set_value(ID3DXBaseEffect *iface, D3DXHANDLE handle, const void *data, UINT size)
{
	effect *const self = SELF(iface);
	parameter *const own = find_parameter(self, handle);
	if (!own || !data || size < own->bytes || is_shader(own->type) || is_sampler(own->type))
		return D3DERR_INVALIDCALL;
	void *const to = writable(self, own);
	if (!to)
		return E_OUTOFMEMORY;
	keep_value(own, to, data);
	return D3D_OK;
}

/* A texture or shader that is read is the caller's to release; a string stays the effect's. */
static void hand_out(const parameter *own, const void *data)
{
	const UINT count = own->elements ? own->elements : own->members;
	for (UINT index = 0; own->children && index < count; data = (const BYTE *)data + own->children[index++].bytes)
		hand_out(&own->children[index], data);
	if (!own->children && own->class == D3DXPC_OBJECT && (is_texture(own->type) || is_shader(own->type)) && *(IUnknown *const *)data)
		IUnknown_AddRef(*(IUnknown *const *)data);
}

static HRESULT WINAPI base_get_value(ID3DXBaseEffect *iface, D3DXHANDLE handle, void *data, UINT size)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	if (!own || !data || size < own->bytes || is_sampler(own->type))
		return D3DERR_INVALIDCALL;
	memcpy(data, own->data, own->bytes);
	hand_out(own, own->data);
	return D3D_OK;
}

/* Numbers of one kind, one after the other. A whole colour given to a vector of floats becomes its channels, and the other way round. */
static HRESULT set_numbers(ID3DXBaseEffect *iface, D3DXHANDLE handle, const void *data, UINT count, D3DXPARAMETER_TYPE type, BOOL single)
{
	effect *const self = SELF(iface);
	parameter *const own = find_parameter(self, handle);
	const UINT size = own ? own->rows * own->columns : 0;
	if (!own || !data || !is_numeric(own) || (single && own->elements))
		return D3DERR_INVALIDCALL;
	const BOOL color = single && type == D3DXPT_INT && own->type == D3DXPT_FLOAT && own->class == D3DXPC_VECTOR && size > 2;
	if (single && size != 1 && !color)
		return D3DERR_INVALIDCALL;
	scalar *const to = writable(self, own);
	if (!to)
		return E_OUTOFMEMORY;
	if (color) {
		const DWORD bits = *(const DWORD *)data;
		for (UINT index = 0; index < size; ++index)
			to[index].number = (float)(bits >> (index < 3 ? 16 - 8 * index : 24) & 255) / 255.0f;
		return D3D_OK;
	}
	for (UINT index = 0; index < MIN(count, own->bytes / 4); ++index)
		to[index] = convert_scalar(((const scalar *)data)[index], type, own->type);
	return D3D_OK;
}

static HRESULT get_numbers(ID3DXBaseEffect *iface, D3DXHANDLE handle, void *data, UINT count, D3DXPARAMETER_TYPE type, BOOL single)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	const UINT size = own ? own->rows * own->columns : 0;
	if (!own || !data || !is_numeric(own) || (single && own->elements))
		return D3DERR_INVALIDCALL;
	const scalar *const from = own->data;
	if (single && size != 1) {
		if (type != D3DXPT_INT || own->type != D3DXPT_FLOAT || own->class != D3DXPC_VECTOR || size < 3)
			return D3DERR_INVALIDCALL;
		DWORD bits = 0;
		for (UINT index = 0; index < size; ++index)
			bits |= (DWORD)(MIN(MAX(from[index].number, 0.0f), 1.0f) * 255.0f) << (index < 3 ? 16 - 8 * index : 24);
		*(DWORD *)data = bits;
		return D3D_OK;
	}
	for (UINT index = 0; index < MIN(count, own->bytes / 4); ++index)
		((scalar *)data)[index] = convert_scalar(from[index], own->type, type);
	return D3D_OK;
}

#define NUMBERS(name, plain, type) \
	static HRESULT WINAPI base_set_##name(ID3DXBaseEffect *iface, D3DXHANDLE handle, plain value) \
	{ \
		return set_numbers(iface, handle, &value, 1, type, TRUE); \
	} \
	static HRESULT WINAPI base_get_##name(ID3DXBaseEffect *iface, D3DXHANDLE handle, plain *out) \
	{ \
		return get_numbers(iface, handle, out, 1, type, TRUE); \
	} \
	static HRESULT WINAPI base_set_##name##s(ID3DXBaseEffect *iface, D3DXHANDLE handle, const plain *values, UINT count) \
	{ \
		return set_numbers(iface, handle, values, count, type, FALSE); \
	} \
	static HRESULT WINAPI base_get_##name##s(ID3DXBaseEffect *iface, D3DXHANDLE handle, plain *out, UINT count) \
	{ \
		return get_numbers(iface, handle, out, count, type, FALSE); \
	}
NUMBERS(bool, BOOL, D3DXPT_BOOL)
NUMBERS(int, INT, D3DXPT_INT)
NUMBERS(float, FLOAT, D3DXPT_FLOAT)

static HRESULT set_vectors(ID3DXBaseEffect *iface, D3DXHANDLE handle, const D3DXVECTOR4 *values, UINT count, BOOL single)
{
	effect *const self = SELF(iface);
	parameter *const own = find_parameter(self, handle);
	if (!own || !values || (own->class != D3DXPC_SCALAR && own->class != D3DXPC_VECTOR) || (single ? own->elements : !own->elements || count > own->elements))
		return D3DERR_INVALIDCALL;
	scalar *to = writable(self, own);
	if (!to)
		return E_OUTOFMEMORY;
	/* A whole number takes a vector as a colour. */
	if (single && own->type == D3DXPT_INT && own->class == D3DXPC_SCALAR) {
		const float *const from = (const float *)values;
		to->bits = 0;
		for (UINT index = 0; index < 4; ++index)
			to->bits |= (DWORD)(MIN(MAX(from[index], 0.0f), 1.0f) * 255.0f + 0.5f) << (index < 3 ? 16 - 8 * index : 24);
		return D3D_OK;
	}
	for (UINT index = 0; index < count; ++index)
		for (UINT column = 0; column < own->columns; ++column) {
			scalar value;
			value.number = ((const float *)&values[index])[column];
			*to++ = convert_scalar(value, D3DXPT_FLOAT, own->type);
		}
	return D3D_OK;
}

static HRESULT get_vectors(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXVECTOR4 *out, UINT count, BOOL single)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	if (!own || !out || (own->class != D3DXPC_SCALAR && own->class != D3DXPC_VECTOR) || (single ? own->elements : !own->elements || count > own->elements))
		return D3DERR_INVALIDCALL;
	const scalar *from = own->data;
	if (single && own->type == D3DXPT_INT && own->class == D3DXPC_SCALAR) {
		for (UINT index = 0; index < 4; ++index)
			((float *)out)[index] = (float)(from->bits >> (index < 3 ? 16 - 8 * index : 24) & 255) / 255.0f;
		return D3D_OK;
	}
	for (UINT index = 0; index < count; ++index)
		for (UINT column = 0; column < 4; ++column)
			((float *)&out[index])[column] = column < own->columns ? convert_scalar(*from++, own->type, D3DXPT_FLOAT).number : 0;
	return D3D_OK;
}

static HRESULT WINAPI base_set_vector(ID3DXBaseEffect *iface, D3DXHANDLE handle, const D3DXVECTOR4 *value)
{
	return set_vectors(iface, handle, value, 1, TRUE);
}

static HRESULT WINAPI base_get_vector(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXVECTOR4 *out)
{
	return get_vectors(iface, handle, out, 1, TRUE);
}

static HRESULT WINAPI base_set_vectors(ID3DXBaseEffect *iface, D3DXHANDLE handle, const D3DXVECTOR4 *values, UINT count)
{
	return set_vectors(iface, handle, values, count, FALSE);
}

static HRESULT WINAPI base_get_vectors(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXVECTOR4 *out, UINT count)
{
	return get_vectors(iface, handle, out, count, FALSE);
}

/* The rows of a matrix lie one after the other; a smaller one takes its part of the whole and leaves zeros outside it when read. */
static HRESULT set_matrices(ID3DXBaseEffect *iface, D3DXHANDLE handle, const D3DXMATRIX *values, const D3DXMATRIX *const *pointers, UINT count,
	BOOL transposed, BOOL single)
{
	effect *const self = SELF(iface);
	parameter *const own = find_parameter(self, handle);
	if (!own || (!values && !pointers) || !is_matrix(own) || (single ? own->elements : !own->elements || count > own->elements))
		return D3DERR_INVALIDCALL;
	scalar *to = writable(self, own);
	if (!to)
		return E_OUTOFMEMORY;
	for (UINT index = 0; index < count; ++index) {
		const D3DXMATRIX *const from = pointers ? pointers[index] : &values[index];
		for (UINT row = 0; row < own->rows; ++row)
			for (UINT column = 0; column < own->columns; ++column) {
				scalar value;
				value.number = transposed ? from->m[column][row] : from->m[row][column];
				*to++ = convert_scalar(value, D3DXPT_FLOAT, own->type);
			}
	}
	return D3D_OK;
}

static HRESULT get_matrices(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXMATRIX *out, D3DXMATRIX **pointers, UINT count, BOOL transposed, BOOL single)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	if (!own || (!out && !pointers) || !is_matrix(own) || (single ? own->elements : !own->elements || count > own->elements))
		return D3DERR_INVALIDCALL;
	const scalar *from = own->data;
	for (UINT index = 0; index < count; ++index) {
		D3DXMATRIX *const to = pointers ? pointers[index] : &out[index];
		memset(to, 0, sizeof *to);
		for (UINT row = 0; row < own->rows; ++row)
			for (UINT column = 0; column < own->columns; ++column)
				*(transposed ? &to->m[column][row] : &to->m[row][column]) = convert_scalar(*from++, own->type, D3DXPT_FLOAT).number;
	}
	return D3D_OK;
}

#define MATRICES(name, transposed) \
	static HRESULT WINAPI base_set_##name(ID3DXBaseEffect *iface, D3DXHANDLE handle, const D3DXMATRIX *value) \
	{ \
		return set_matrices(iface, handle, value, NULL, 1, transposed, TRUE); \
	} \
	static HRESULT WINAPI base_get_##name(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXMATRIX *out) \
	{ \
		return get_matrices(iface, handle, out, NULL, 1, transposed, TRUE); \
	} \
	static HRESULT WINAPI base_set_##name##_array(ID3DXBaseEffect *iface, D3DXHANDLE handle, const D3DXMATRIX *values, UINT count) \
	{ \
		return set_matrices(iface, handle, values, NULL, count, transposed, FALSE); \
	} \
	static HRESULT WINAPI base_get_##name##_array(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXMATRIX *out, UINT count) \
	{ \
		return get_matrices(iface, handle, out, NULL, count, transposed, FALSE); \
	} \
	static HRESULT WINAPI base_set_##name##_pointers(ID3DXBaseEffect *iface, D3DXHANDLE handle, const D3DXMATRIX **values, UINT count) \
	{ \
		return set_matrices(iface, handle, NULL, values, count, transposed, FALSE); \
	} \
	static HRESULT WINAPI base_get_##name##_pointers(ID3DXBaseEffect *iface, D3DXHANDLE handle, D3DXMATRIX **out, UINT count) \
	{ \
		return get_matrices(iface, handle, NULL, out, count, transposed, FALSE); \
	}
MATRICES(matrix, FALSE)
MATRICES(transposed, TRUE)

/* An object that is no array, of the kind asked for. */
static HRESULT get_object(ID3DXBaseEffect *iface, D3DXHANDLE handle, BOOL (*fits)(D3DXPARAMETER_TYPE), IUnknown **out)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	if (!own || !out || own->elements || own->class != D3DXPC_OBJECT || !fits(own->type))
		return D3DERR_INVALIDCALL;
	*out = *(IUnknown *const *)own->data;
	if (*out)
		IUnknown_AddRef(*out);
	return D3D_OK;
}

static BOOL is_vertex_shader(D3DXPARAMETER_TYPE type)
{
	return type == D3DXPT_VERTEXSHADER;
}

static BOOL is_pixel_shader(D3DXPARAMETER_TYPE type)
{
	return type == D3DXPT_PIXELSHADER;
}

static HRESULT WINAPI base_set_string(ID3DXBaseEffect *iface, D3DXHANDLE handle, const char *text)
{
	effect *const self = SELF(iface);
	parameter *const own = find_parameter(self, handle);
	if (!own || !text || own->type != D3DXPT_STRING || own->elements)
		return D3DERR_INVALIDCALL;
	void *const to = writable(self, own);
	if (!to)
		return E_OUTOFMEMORY;
	keep_value(own, to, &text);
	return D3D_OK;
}

static HRESULT WINAPI base_get_string(ID3DXBaseEffect *iface, D3DXHANDLE handle, const char **out)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	if (!own || !out || own->type != D3DXPT_STRING || own->elements)
		return D3DERR_INVALIDCALL;
	*out = *(const char *const *)own->data;
	return D3D_OK;
}

static HRESULT WINAPI base_set_texture(ID3DXBaseEffect *iface, D3DXHANDLE handle, IDirect3DBaseTexture9 *texture)
{
	effect *const self = SELF(iface);
	parameter *const own = find_parameter(self, handle);
	if (!own || own->elements || own->class != D3DXPC_OBJECT || !is_texture(own->type))
		return D3DERR_INVALIDCALL;
	void *const to = writable(self, own);
	if (!to)
		return E_OUTOFMEMORY;
	keep_value(own, to, &texture);
	return D3D_OK;
}

static HRESULT WINAPI base_get_texture(ID3DXBaseEffect *iface, D3DXHANDLE handle, IDirect3DBaseTexture9 **out)
{
	return get_object(iface, handle, is_texture, (IUnknown **)out);
}

static HRESULT WINAPI base_get_pixel_shader(ID3DXBaseEffect *iface, D3DXHANDLE handle, IDirect3DPixelShader9 **out)
{
	return get_object(iface, handle, is_pixel_shader, (IUnknown **)out);
}

static HRESULT WINAPI base_get_vertex_shader(ID3DXBaseEffect *iface, D3DXHANDLE handle, IDirect3DVertexShader9 **out)
{
	return get_object(iface, handle, is_vertex_shader, (IUnknown **)out);
}

/* The range only says which elements a program needs on the device: it always gets them all. */
static HRESULT WINAPI base_set_range(ID3DXBaseEffect *iface, D3DXHANDLE handle, UINT start, UINT end)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	return own && own->elements && start < end && end <= own->elements ? D3D_OK : D3DERR_INVALIDCALL;
}

const ID3DXBaseEffectVtbl base_methods = {base_query, base_add, base_release, base_desc, base_parameter_desc, base_technique_desc, base_pass_desc,
	base_function_desc, base_parameter, base_parameter_by_name, base_parameter_by_semantic, base_element, base_technique, base_technique_by_name,
	base_pass, base_pass_by_name, base_function, base_function_by_name, base_annotation, base_annotation_by_name, base_set_value, base_get_value,
	base_set_bool, base_get_bool, base_set_bools, base_get_bools, base_set_int, base_get_int, base_set_ints, base_get_ints, base_set_float,
	base_get_float, base_set_floats, base_get_floats, base_set_vector, base_get_vector, base_set_vectors, base_get_vectors, base_set_matrix,
	base_get_matrix, base_set_matrix_array, base_get_matrix_array, base_set_matrix_pointers, base_get_matrix_pointers, base_set_transposed,
	base_get_transposed, base_set_transposed_array, base_get_transposed_array, base_set_transposed_pointers, base_get_transposed_pointers,
	base_set_string, base_get_string, base_set_texture, base_get_texture, base_get_pixel_shader, base_get_vertex_shader, base_set_range};
