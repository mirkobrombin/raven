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
