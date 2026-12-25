/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The types and the variables of effects: what every kind has in common. */
#include "effect.h"

/* ---- types ---- */

static BOOL WINAPI type_valid(ID3D10EffectType *iface)
{
	return ((type *)iface)->valid;
}

static HRESULT WINAPI type_desc(ID3D10EffectType *iface, D3D10_EFFECT_TYPE_DESC *out)
{
	const type *const self = (type *)iface;
	if (!self->valid)
		return E_FAIL;
	if (!out)
		return E_INVALIDARG;
	out->TypeName = self->name;
	out->Class = self->form;
	out->Type = self->kind;
	out->Elements = self->elements;
	out->Members = self->member_count;
	out->Rows = self->rows;
	out->Columns = self->columns;
	out->PackedSize = self->packed;
	out->UnpackedSize = self->unpacked;
	out->Stride = self->stride;
	return S_OK;
}

static ID3D10EffectType *WINAPI type_member(ID3D10EffectType *iface, UINT index)
{
	const type *const self = (type *)iface;
	return &(index < self->member_count ? self->members[index].type : &no_type)->iface;
}

static ID3D10EffectType *WINAPI type_member_named(ID3D10EffectType *iface, const char *name)
{
	const type *const self = (type *)iface;
	for (UINT index = 0; name && index < self->member_count; ++index)
		if (self->members[index].name && !strcmp(self->members[index].name, name))
			return &self->members[index].type->iface;
	return &no_type.iface;
}

static ID3D10EffectType *WINAPI type_member_meant(ID3D10EffectType *iface, const char *semantic)
{
	const type *const self = (type *)iface;
	for (UINT index = 0; semantic && index < self->member_count; ++index)
		if (self->members[index].semantic && same_word(self->members[index].semantic, semantic))
			return &self->members[index].type->iface;
	return &no_type.iface;
}

static const char *WINAPI type_member_name(ID3D10EffectType *iface, UINT index)
{
	const type *const self = (type *)iface;
	return index < self->member_count ? self->members[index].name : NULL;
}

static const char *WINAPI type_member_semantic(ID3D10EffectType *iface, UINT index)
{
	const type *const self = (type *)iface;
	return index < self->member_count ? self->members[index].semantic : NULL;
}

const ID3D10EffectTypeVtbl type_methods = {type_valid, type_desc, type_member, type_member_named, type_member_meant, type_member_name, type_member_semantic};

type no_type = {{(void *)&type_methods}};

/* ---- variables ---- */

static const void *const methods_of[KINDS];

static const ID3D10EffectVariableVtbl plain_methods = {VARIABLE_METHODS};

static const void *const methods_of[KINDS] = {&plain_methods, &buffer_methods, &scalar_methods, &vector_methods, &matrix_methods, &string_methods, &resource_methods,
	&target_methods, &depth_target_methods, &shader_methods, &blend_methods, &depth_methods, &raster_methods, &sampler_methods};

variable *no_variable(enum variable_kind kind)
{
	static variable none[KINDS];
	variable *const self = &none[kind];
	/* Every thread writes the same. */
	self->type = &no_type;
	self->kind = kind;
	self->iface.lpVtbl = (void *)methods_of[kind];
	return self;
}

void variable_init(variable *self, effect *of, enum variable_kind kind, type *type)
{
	self->iface.lpVtbl = (void *)methods_of[kind];
	self->kind = kind;
	self->effect = of;
	self->type = type;
}

static enum variable_kind kind_of(const type *type)
{
	switch (type->form) {
	case D3D10_SVC_SCALAR: return KIND_SCALAR;
	case D3D10_SVC_VECTOR: return KIND_VECTOR;
	case D3D10_SVC_MATRIX_ROWS: case D3D10_SVC_MATRIX_COLUMNS: return KIND_MATRIX;
	case D3D10_SVC_STRUCT: return KIND_NONE;
	default: break;
	}
	switch (type->kind) {
	case D3D10_SVT_STRING: return KIND_STRING;
	case D3D10_SVT_BLEND: return KIND_BLEND;
	case D3D10_SVT_DEPTHSTENCIL: return KIND_DEPTH;
	case D3D10_SVT_RASTERIZER: return KIND_RASTER;
	case D3D10_SVT_SAMPLER: return KIND_SAMPLER;
	case D3D10_SVT_PIXELSHADER: case D3D10_SVT_VERTEXSHADER: case D3D10_SVT_GEOMETRYSHADER: return KIND_SHADER;
	case D3D10_SVT_RENDERTARGETVIEW: return KIND_TARGET;
	case D3D10_SVT_DEPTHSTENCILVIEW: return KIND_DEPTH_TARGET;
	case D3D10_SVT_CBUFFER: case D3D10_SVT_TBUFFER: return KIND_BUFFER;
	default: return KIND_RESOURCE;
	}
}

/* The variable, its members and its elements, all over the same bytes or things. The caller has set everything but these. */
HRESULT variable_build(variable *self, effect *of, type *type, BYTE *bytes)
{
	variable_init(self, of, kind_of(type), type);
	self->bytes = bytes;
	if (type->member_count) {
		self->members = keep(of, type->member_count * sizeof *self->members);
		if (!self->members)
			return E_OUTOFMEMORY;
		for (UINT index = 0; index < type->member_count; ++index) {
			variable *const part = &self->members[index];
			const member *const from = &type->members[index];
			part->name = from->name;
			part->semantic = from->semantic;
			part->buffer = self->buffer;
			part->offset = self->offset + from->offset;
			const HRESULT result = variable_build(part, of, from->type, bytes ? bytes + from->offset : NULL);
			if (FAILED(result))
				return result;
		}
	}
	if (type->elements) {
		self->elements = keep(of, type->elements * sizeof *self->elements);
		if (!self->elements)
			return E_OUTOFMEMORY;
		for (UINT index = 0; index < type->elements; ++index) {
			variable *const part = &self->elements[index];
			part->name = self->name;
			part->semantic = self->semantic;
			part->buffer = self->buffer;
			part->annotations = self->annotations;
			part->annotation_count = self->annotation_count;
			part->offset = self->offset + index * type->stride;
			const HRESULT result = variable_build(part, of, type->element, bytes ? bytes + index * type->stride : NULL);
			if (FAILED(result))
				return result;
		}
	}
	return S_OK;
}

BOOL WINAPI variable_valid(variable *self)
{
	return self->effect != NULL;
}

type *WINAPI variable_type(variable *self)
{
	return self->type;
}

HRESULT WINAPI variable_desc(variable *self, D3D10_EFFECT_VARIABLE_DESC *out)
{
	if (!self->effect)
		return E_FAIL;
	if (!out)
		return E_INVALIDARG;
	const BOOL named = !self->effect->optimized;
	out->Name = named ? self->name : NULL;
	out->Semantic = named ? self->semantic : NULL;
	out->Flags = self->flags;
	out->Annotations = self->annotation_count;
	out->BufferOffset = self->offset;
	out->ExplicitBindPoint = self->flags & D3D10_EFFECT_VARIABLE_EXPLICIT_BIND_POINT ? self->bind : 0;
	return S_OK;
}

static variable *named(variable *list, UINT count, const char *name)
{
	for (UINT index = 0; name && index < count; ++index)
		if (list[index].name && !strcmp(list[index].name, name))
			return &list[index];
	return no_variable(KIND_NONE);
}

variable *WINAPI variable_annotation(variable *self, UINT index)
{
	return index < self->annotation_count ? &self->annotations[index] : no_variable(KIND_NONE);
}

variable *WINAPI variable_annotation_named(variable *self, const char *name)
{
	return named(self->annotations, self->annotation_count, name);
}

variable *WINAPI variable_member(variable *self, UINT index)
{
	return index < self->type->member_count && self->members ? &self->members[index] : no_variable(KIND_NONE);
}

variable *WINAPI variable_member_named(variable *self, const char *name)
{
	return named(self->members, self->members ? self->type->member_count : 0, name);
}

variable *WINAPI variable_member_meant(variable *self, const char *semantic)
{
	for (UINT index = 0; semantic && self->members && index < self->type->member_count; ++index)
		if (self->members[index].semantic && same_word(self->members[index].semantic, semantic))
			return &self->members[index];
	return no_variable(KIND_NONE);
}

variable *WINAPI variable_element(variable *self, UINT index)
{
	return index < self->type->elements && self->elements ? &self->elements[index] : no_variable(KIND_NONE);
}

variable *WINAPI variable_parent(variable *self)
{
	return self->buffer ? self->buffer : no_variable(KIND_BUFFER);
}

/* The interface of a kind is had by a variable of that kind only. */
#define AS(name, wanted) \
	variable *WINAPI name(variable *self) \
	{ \
		return self->kind == wanted ? self : no_variable(wanted); \
	}
AS(as_scalar, KIND_SCALAR)
AS(as_vector, KIND_VECTOR)
AS(as_matrix, KIND_MATRIX)
AS(as_string, KIND_STRING)
AS(as_resource, KIND_RESOURCE)
AS(as_target, KIND_TARGET)
AS(as_depth_target, KIND_DEPTH_TARGET)
AS(as_buffer, KIND_BUFFER)
AS(as_shader, KIND_SHADER)
AS(as_blend, KIND_BLEND)
AS(as_depth, KIND_DEPTH)
AS(as_raster, KIND_RASTER)
AS(as_sampler, KIND_SAMPLER)
