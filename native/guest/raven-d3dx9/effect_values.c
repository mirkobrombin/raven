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
