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
