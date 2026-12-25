/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Effects and the pools they share variables in. */
#include "effect.h"

/* What lives as long as an effect does. */
void *keep(effect *self, size_t size)
{
	block *const own = size <= (size_t)-1 - sizeof *own ? ALLOC(sizeof *own + size) : NULL;
	if (!own)
		return NULL;
	own->next = self->blocks;
	self->blocks = own;
	return own->data;
}

BOOL same_word(const char *a, const char *b)
{
	return !lstrcmpiA(a, b);
}

variable *effect_variable(effect *of, const char *name, BOOL buffer, UINT *element)
{
	size_t length = strlen(name);
	*element = 0;
	/* An array may be named whole, or by the element that is read. */
	if (length > 3 && name[length - 1] == ']') {
		size_t at = length - 1;
		while (at && name[at] != '[')
			--at;
		for (size_t digit = at + 1; name[digit] >= '0' && name[digit] <= '9'; ++digit)
			*element = *element * 10 + (UINT)(name[digit] - '0');
		length = at;
	}
	variable **const list = buffer ? of->buffers : of->variables;
	const UINT count = buffer ? of->buffer_count : of->variable_count;
	for (UINT index = 0; index < count; ++index) {
		const char *const own = list[index]->name;
		if (own && strlen(own) == length && !memcmp(own, name, length))
			return list[index];
	}
	return of->pool ? effect_variable(of->pool, name, buffer, element) : NULL;
}

/* ---- effects ---- */

static HRESULT WINAPI effect_query(ID3D10Effect *iface, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_ID3D10Effect) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	CALL(iface, AddRef);
	return S_OK;
}

static ULONG WINAPI effect_add(ID3D10Effect *iface)
{
	return InterlockedIncrement(&((effect *)iface)->references);
}

static void drop(void *place)
{
	IUnknown *const object = *(IUnknown **)place;
	if (object)
		CALL(object, Release);
}

/* An object of Direct3D 10 that nothing holds any more is no longer the device's either; the one below keeps what is bound to it. */
static void drop_state(ID3D10Device *device, enum variable_kind kind, IUnknown *object)
{
	IUnknown *bound = NULL;
	float factor[4];
	UINT number = 0;
	if (!object)
		return;
	CALL(object, AddRef);
	if (CALL(object, Release) == 1 && device) {
		if (kind == KIND_BLEND)
			CALL(device, OMGetBlendState, (ID3D10BlendState **)&bound, factor, &number);
		else if (kind == KIND_DEPTH)
			CALL(device, OMGetDepthStencilState, (ID3D10DepthStencilState **)&bound, &number);
		else if (kind == KIND_RASTER)
			CALL(device, RSGetState, (ID3D10RasterizerState **)&bound);
		if (bound == object) {
			if (kind == KIND_BLEND)
				CALL(device, OMSetBlendState, NULL, factor, number);
			else if (kind == KIND_DEPTH)
				CALL(device, OMSetDepthStencilState, NULL, number);
			else
				CALL(device, RSSetState, NULL);
		}
		if (bound)
			CALL(bound, Release);
	}
	CALL(object, Release);
}

static void drop_shaders(shader *shaders, UINT count)
{
	for (UINT index = 0; shaders && index < count; ++index) {
		drop(&shaders[index].object);
		drop(&shaders[index].signature);
	}
}

static void drop_variable(variable *self)
{
	const UINT count = things_of(self);
	if (!self->at.objects)
		return;
	switch (self->kind) {
	case KIND_RESOURCE: case KIND_TARGET: case KIND_DEPTH_TARGET:
		for (UINT index = 0; index < count; ++index)
			drop(&self->at.objects[index]);
		break;
	case KIND_SHADER:
		drop_shaders(self->at.shaders, count);
		break;
	case KIND_BLEND: case KIND_DEPTH: case KIND_RASTER: case KIND_SAMPLER:
		for (UINT index = 0; index < count; ++index)
			drop_state(self->effect->device, self->kind, self->at.states[index].object);
		break;
	case KIND_BUFFER:
		drop(&self->at.buffer->own_view);
		drop(&self->at.buffer->given_view);
		drop(&self->at.buffer->own);
		drop(&self->at.buffer->given);
		break;
	default:
		break;
	}
}

static void effect_free(effect *self)
{
	for (UINT index = 0; index < self->buffer_count; ++index)
		drop_variable(self->buffers[index]);
	for (UINT index = 0; index < self->variable_count; ++index)
		drop_variable(self->variables[index]);
	for (UINT index = 0; index < self->technique_count; ++index)
		for (UINT place = 0; place < self->techniques[index].pass_count; ++place) {
			const pass *const own = &self->techniques[index].passes[place];
			for (UINT state = 0; state < own->assignment_count; ++state) {
				variable *const of = own->assignments[state].variable;
				if (of && of->kind == KIND_SHADER && of->at.shaders && of->at.shaders[0].is_inline)
					drop_variable(of);
			}
		}
	if (self->shared)
		CALL(self->shared, Release);
	if (self->device)
		CALL(self->device, Release);
	while (self->blocks) {
		block *const own = self->blocks;
		self->blocks = own->next;
		FREE(own);
	}
	FREE(self);
}

static ULONG WINAPI effect_release(ID3D10Effect *iface)
{
	effect *const self = (effect *)iface;
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left)
		effect_free(self);
	return left;
}

static BOOL WINAPI effect_valid(ID3D10Effect *iface)
{
	(void)iface;
	return TRUE;
}

static BOOL WINAPI effect_is_pool(ID3D10Effect *iface)
{
	return ((effect *)iface)->is_pool;
}

static HRESULT WINAPI effect_device(ID3D10Effect *iface, ID3D10Device **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((effect *)iface)->device;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI effect_desc(ID3D10Effect *iface, D3D10_EFFECT_DESC *out)
{
	const effect *const self = (effect *)iface;
	if (!out)
		return E_INVALIDARG;
	out->IsChildEffect = self->pool != NULL;
	out->ConstantBuffers = self->buffer_count;
	out->SharedConstantBuffers = self->pool ? self->pool->buffer_count : 0;
	out->GlobalVariables = self->variable_count;
	out->SharedGlobalVariables = self->pool ? self->pool->variable_count : 0;
	out->Techniques = self->technique_count;
	return S_OK;
}

static ID3D10EffectConstantBuffer *WINAPI effect_buffer(ID3D10Effect *iface, UINT index)
{
	const effect *self = (effect *)iface;
	if (index >= self->buffer_count && self->pool) {
		index -= self->buffer_count;
		self = self->pool;
	}
	return (ID3D10EffectConstantBuffer *)(index < self->buffer_count ? self->buffers[index] : no_variable(KIND_BUFFER));
}

/* What an effect shares with others comes after what is its own. */
static variable *named(const effect *self, BOOL buffer, const char *name)
{
	for (; name && self && !self->optimized; self = self->pool) {
		variable *const *const list = buffer ? self->buffers : self->variables;
		const UINT count = buffer ? self->buffer_count : self->variable_count;
		for (UINT index = 0; index < count; ++index)
			if (list[index]->name && !strcmp(list[index]->name, name))
				return list[index];
	}
	return NULL;
}

static ID3D10EffectConstantBuffer *WINAPI effect_buffer_named(ID3D10Effect *iface, const char *name)
{
	variable *const found = named((effect *)iface, TRUE, name);
	return (ID3D10EffectConstantBuffer *)(found ? found : no_variable(KIND_BUFFER));
}

static ID3D10EffectVariable *WINAPI effect_variable_at(ID3D10Effect *iface, UINT index)
{
	const effect *self = (effect *)iface;
	if (index >= self->variable_count && self->pool) {
		index -= self->variable_count;
		self = self->pool;
	}
	return &(index < self->variable_count ? self->variables[index] : no_variable(KIND_NONE))->iface;
}

static ID3D10EffectVariable *WINAPI effect_variable_named(ID3D10Effect *iface, const char *name)
{
	variable *const found = named((effect *)iface, FALSE, name);
	return &(found ? found : no_variable(KIND_NONE))->iface;
}

static ID3D10EffectVariable *WINAPI effect_variable_meant(ID3D10Effect *iface, const char *semantic)
{
	for (const effect *self = (effect *)iface; semantic && self && !self->optimized; self = self->pool)
		for (UINT index = 0; index < self->variable_count; ++index)
			if (self->variables[index]->semantic && same_word(self->variables[index]->semantic, semantic))
				return &self->variables[index]->iface;
	return &no_variable(KIND_NONE)->iface;
}
