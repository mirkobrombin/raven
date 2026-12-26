/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Running an effect: its passes give their states and the constants of their shaders to the device, or to the program's own manager. */
#include "effect.h"

enum state_kind { RENDER, STAGE };

static const struct {
	enum state_kind kind;
	UINT number;
	BOOL floating;
} device_states[] = {
#define STATE(kind, number, floating) {kind, number, floating},
#include "effect_states.inc"
#undef STATE
};

/* The states that follow those above, in the same count. */
enum { OP_PATCH = COUNT(device_states), OP_FVF, OP_PROJECTION, OP_VIEW, OP_WORLD, OP_TEXTURE_TRANSFORM, OP_MATERIAL, OP_LIGHT = OP_MATERIAL + 5,
	OP_LIGHT_ENABLE = OP_LIGHT + 13, OP_VERTEX_SHADER, OP_PIXEL_SHADER, OP_VERTEX_CONSTANTS, OP_PIXEL_CONSTANTS = OP_VERTEX_CONSTANTS + 8,
	OP_TEXTURE = OP_PIXEL_CONSTANTS + 8, OP_SAMPLER = OP_TEXTURE + 14 };
_Static_assert(OP_TEXTURE == 164 && OP_SAMPLER == 178, "the states of an effect are out of their places");

/* The numbers of a material and of a light in the order of their states. */
static const struct {
	BYTE offset, size;
} material_fields[] = {
	{offsetof(D3DMATERIAL9, Diffuse), 16}, {offsetof(D3DMATERIAL9, Ambient), 16}, {offsetof(D3DMATERIAL9, Specular), 16},
	{offsetof(D3DMATERIAL9, Emissive), 16}, {offsetof(D3DMATERIAL9, Power), 4}},
	light_fields[] = {{offsetof(D3DLIGHT9, Type), 4}, {offsetof(D3DLIGHT9, Diffuse), 16}, {offsetof(D3DLIGHT9, Specular), 16},
	{offsetof(D3DLIGHT9, Ambient), 16}, {offsetof(D3DLIGHT9, Position), 12}, {offsetof(D3DLIGHT9, Direction), 12}, {offsetof(D3DLIGHT9, Range), 4},
	{offsetof(D3DLIGHT9, Falloff), 4}, {offsetof(D3DLIGHT9, Attenuation0), 4}, {offsetof(D3DLIGHT9, Attenuation1), 4},
	{offsetof(D3DLIGHT9, Attenuation2), 4}, {offsetof(D3DLIGHT9, Theta), 4}, {offsetof(D3DLIGHT9, Phi), 4}};

/* A call to the manager or to the device, which have the same methods but for a few names. */
#define SET(to, name, ...) ((to)->manager ? (to)->manager->lpVtbl->name((to)->manager, __VA_ARGS__) : (to)->device->lpVtbl->name((to)->device, __VA_ARGS__))

/* What a state's value is now: the numbers or object at `data`, of the shape of a parameter. It changed if what it is made of did. */
typedef struct {
	const parameter *shape;
	const void *data;
	BOOL changed;
} current_value;

static HRESULT resolve(const effect_state *state, ULONG64 since, current_value *out)
{
	out->shape = state->value;
	out->data = state->value->data;
	out->changed = !since;
	switch (state->source) {
	case SOURCE_CONSTANT:
		break;
	case SOURCE_PARAMETER:
		out->shape = state->referenced;
		out->data = state->referenced->data;
		out->changed |= state->referenced->top->block->changed > since;
		break;
	case SOURCE_EXPRESSION:
		out->changed |= program_changed(state->program, since);
		if (out->changed)
			evaluate_program(state->program, state->value->type, state->value->bytes / 4, state->value->data);
		break;
	case SOURCE_SELECTOR: {
		const parameter *const list = state->referenced;
		scalar at;
		out->changed |= program_changed(state->program, since) || list->top->block->changed > since;
		evaluate_program(state->program, D3DXPT_INT, 1, &at);
		if (at.whole < 0 || (UINT)at.whole >= MAX(list->elements, 1))
			return E_FAIL;
		out->shape = list->elements ? &list->children[at.whole] : list;
		out->data = out->shape->data;
		break;
	}
	}
	return D3D_OK;
}

/* One value as the device takes it: a number of the state's own kind, and a vector as a colour. */
static DWORD state_value(const current_value *from, BOOL floating)
{
	const parameter *const shape = from->shape;
	const scalar *const values = from->data;
	if (shape->class == D3DXPC_VECTOR && shape->type == D3DXPT_FLOAT && shape->columns > 2 && !floating) {
		DWORD color = shape->columns < 4 ? 0xff000000 : 0;
		for (UINT index = 0; index < shape->columns; ++index)
			color |= (DWORD)(MIN(MAX(values[index].number, 0.0f), 1.0f) * 255.0f + 0.5f) << (index < 3 ? 16 - 8 * index : 24);
		return color;
	}
	if (shape->type == D3DXPT_BOOL && !floating)
		return values->truth != 0;
	return convert_scalar(*values, shape->type, floating ? D3DXPT_FLOAT : D3DXPT_INT).bits;
}

static void read_floats(const current_value *from, float *out, UINT count)
{
	for (UINT index = 0; index < MIN(count, from->shape->bytes / 4); ++index)
		out[index] = convert_scalar(((const scalar *)from->data)[index], from->shape->type, D3DXPT_FLOAT).number;
}

static HRESULT apply_sampler(const state_target *to, const parameter *sampler, UINT stage, ULONG64 since)
{
	HRESULT result = D3D_OK;
	for (UINT index = 0; sampler->sampler && index < sampler->sampler->count; ++index) {
		const effect_state *const state = &sampler->sampler->states[index];
		current_value value;
		HRESULT own = resolve(state, since, &value);
		if (SUCCEEDED(own) && value.changed && state->operation == OP_TEXTURE)
			own = SET(to, SetTexture, stage, *(IDirect3DBaseTexture9 *const *)value.data);
		else if (SUCCEEDED(own) && value.changed && state->operation > OP_TEXTURE && state->operation < OP_SAMPLER)
			own = SET(to, SetSamplerState, stage, (D3DSAMPLERSTATETYPE)(state->operation - OP_TEXTURE),
				state_value(&value, state->operation - OP_TEXTURE == D3DSAMP_MIPMAPLODBIAS));
		if (FAILED(own))
			result = own;
	}
	return result;
}

static HRESULT apply_shader(const effect *self, const state_target *to, const current_value *value, DWORD flags, ULONG64 since)
{
	const BOOL pixel = value->shape->type == D3DXPT_PIXELSHADER;
	struct program *const program = value->shape->object < self->object_count ? self->objects[value->shape->object].program : NULL;
	void *const shader = *(void *const *)value->data;
	const parameter *sampler;
	HRESULT result = D3D_OK;
	UINT stage;
	if (value->changed && !(flags & D3DXFX_DONOTSAVESHADERSTATE)) {
		since = 0;
		result = pixel ? SET(to, SetPixelShader, shader) : SET(to, SetVertexShader, shader);
	}
	if (shader && SUCCEEDED(result) && !(flags & D3DXFX_DONOTSAVESHADERSTATE))
		result = apply_constants(program, to, pixel, since);
	for (UINT index = 0; shader && !(flags & D3DXFX_DONOTSAVESAMPLERSTATE) && (sampler = program_sampler(program, index, &stage)); ++index) {
		const HRESULT own = apply_sampler(to, sampler, stage, since);
		if (FAILED(own))
			result = own;
	}
	return result;
}

/* The registers a state sets by itself: how many follow from its value, or from its name. */
static HRESULT apply_state_constants(const state_target *to, UINT operation, UINT first, const current_value *value)
{
	const BOOL pixel = operation >= OP_PIXEL_CONSTANTS;
	const UINT form = operation - (pixel ? OP_PIXEL_CONSTANTS : OP_VERTEX_CONSTANTS);
	const D3DXREGISTER_SET set = form == 1 ? D3DXRS_BOOL : form == 2 ? D3DXRS_INT4 : D3DXRS_FLOAT4;
	const UINT width = form == 1 ? 1 : 4, numbers = value->shape->bytes / 4;
	const UINT count = form > 3 ? form - 3 : (numbers + width - 1) / width;
	register_run run;
	run.target = *to;
	run.pixel = pixel;
	run.count = 0;
	run.result = D3D_OK;
	for (UINT line = 0; line < count; ++line) {
		DWORD values[4] = {0};
		for (UINT part = 0; part < width && line * width + part < numbers; ++part)
			values[part] = convert_scalar(((const scalar *)value->data)[line * width + part], value->shape->type,
				form == 1 ? D3DXPT_BOOL : form == 2 ? D3DXPT_INT : D3DXPT_FLOAT).bits;
		put_register(&run, set, first + line, values);
	}
	send_registers(&run);
	return run.result;
}

/* `flags` are those of Begin when states are gathered to be kept, and tell which to leave out. */
static HRESULT apply_state(effect *self, const state_target *to, const effect_state *state, DWORD flags, ULONG64 since)
{
	const UINT operation = state->operation, at = state->index;
	current_value value;
	const HRESULT result = resolve(state, since, &value);
	if (FAILED(result))
		return result;
	if (operation == OP_VERTEX_SHADER || operation == OP_PIXEL_SHADER)
		return is_shader(value.shape->type) ? apply_shader(self, to, &value, flags, since) : D3DERR_INVALIDCALL;
	if (operation == OP_SAMPLER)
		return flags & D3DXFX_DONOTSAVESAMPLERSTATE ? D3D_OK : apply_sampler(to, value.shape, at, since);
	if (!value.changed)
		return D3D_OK;
	if (operation < COUNT(device_states)) {
		const DWORD number = state_value(&value, device_states[operation].floating);
		return device_states[operation].kind == RENDER ? SET(to, SetRenderState, (D3DRENDERSTATETYPE)device_states[operation].number, number)
			: SET(to, SetTextureStageState, at, (D3DTEXTURESTAGESTATETYPE)device_states[operation].number, number);
	}
	if (operation == OP_PATCH) {
		float segments = 0;
		read_floats(&value, &segments, 1);
		return SET(to, SetNPatchMode, segments);
	}
	if (operation == OP_FVF)
		return SET(to, SetFVF, state_value(&value, FALSE));
	if (operation <= OP_TEXTURE_TRANSFORM) {
		D3DXMATRIX matrix;
		D3DXMatrixIdentity(&matrix);
		read_floats(&value, (float *)matrix.m, 16);
		return SET(to, SetTransform, operation == OP_PROJECTION ? D3DTS_PROJECTION : operation == OP_VIEW ? D3DTS_VIEW : operation == OP_WORLD ?
			D3DTS_WORLDMATRIX(at) : (D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE0 + at), (const D3DMATRIX *)&matrix);
	}
	if (operation < OP_LIGHT) {
		const UINT field = operation - OP_MATERIAL;
		read_floats(&value, (float *)((BYTE *)&self->material + material_fields[field].offset), material_fields[field].size / 4);
		self->material_changed = TRUE;
		return D3D_OK;
	}
	if (operation < OP_LIGHT_ENABLE) {
		const UINT field = operation - OP_LIGHT;
		if (at >= COUNT(self->lights))
			return D3DERR_INVALIDCALL;
		BYTE *const place = (BYTE *)&self->lights[at] + light_fields[field].offset;
		if (field)
			read_floats(&value, (float *)place, light_fields[field].size / 4);
		else
			*(DWORD *)place = state_value(&value, FALSE);
		self->light_changed[at] = TRUE;
		return D3D_OK;
	}
	if (operation == OP_LIGHT_ENABLE)
		return SET(to, LightEnable, at, state_value(&value, FALSE) != 0);
	if (operation < OP_TEXTURE)
		return flags & D3DXFX_DONOTSAVESHADERSTATE ? D3D_OK : apply_state_constants(to, operation, at, &value);
	if (flags & D3DXFX_DONOTSAVESAMPLERSTATE)
		return D3D_OK;
	if (operation == OP_TEXTURE)
		return SET(to, SetTexture, at, *(IDirect3DBaseTexture9 *const *)value.data);
	return SET(to, SetSamplerState, at, (D3DSAMPLERSTATETYPE)(operation - OP_TEXTURE), state_value(&value, operation - OP_TEXTURE == D3DSAMP_MIPMAPLODBIAS));
}

static HRESULT apply_pass(effect *self, const state_target *to, const effect_pass *pass, DWORD flags, ULONG64 since)
{
	HRESULT result = D3D_OK;
	for (UINT index = 0; index < pass->list.count; ++index) {
		const HRESULT own = apply_state(self, to, &pass->list.states[index], flags, since);
		if (FAILED(own))
			result = own;
	}
	/* The parts of a material and of a light go together. */
	if (self->material_changed) {
		self->material_changed = FALSE;
		SET(to, SetMaterial, &self->material);
	}
	for (UINT light = 0; light < COUNT(self->lights); ++light)
		if (self->light_changed[light]) {
			self->light_changed[light] = FALSE;
			SET(to, SetLight, light, &self->lights[light]);
		}
	return result;
}

/* The bytes of the shader a pass uses with the values the parameters have now. */
const void *pass_shader(const effect *self, const effect_pass *pass, D3DXPARAMETER_TYPE type)
{
	const UINT operation = type == D3DXPT_PIXELSHADER ? OP_PIXEL_SHADER : OP_VERTEX_SHADER;
	for (UINT index = 0; index < pass->list.count; ++index) {
		current_value value;
		if (pass->list.states[index].operation != operation || FAILED(resolve(&pass->list.states[index], 0, &value)) || !is_shader(value.shape->type) ||
			value.shape->object >= self->object_count || !self->objects[value.shape->object].size)
			continue;
		return self->objects[value.shape->object].data;
	}
	return NULL;
}

/* ---- the interface ---- */

#define SELF(iface) ((effect *)(iface))

static HRESULT WINAPI effect_get_pool(ID3DXEffect *iface, ID3DXEffectPool **out)
{
	effect_pool *const pool = SELF(iface)->pool;
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = pool ? &pool->ID3DXEffectPool_iface : NULL;
	if (*out)
		(*out)->lpVtbl->AddRef(*out);
	return D3D_OK;
}

static HRESULT WINAPI effect_set_technique(ID3DXEffect *iface, D3DXHANDLE handle)
{
	effect_technique *const own = find_technique(SELF(iface), handle);
	if (!own)
		return D3DERR_INVALIDCALL;
	SELF(iface)->technique = own;
	return D3D_OK;
}

static D3DXHANDLE WINAPI effect_technique_now(ID3DXEffect *iface)
{
	return (D3DXHANDLE)(const void *)SELF(iface)->technique;
}

/* A technique is good on a device that made all its shaders. */
static HRESULT WINAPI effect_validate(ID3DXEffect *iface, D3DXHANDLE handle)
{
	const effect *const self = SELF(iface);
	const effect_technique *const own = find_technique(self, handle);
	if (!own)
		return D3DERR_INVALIDCALL;
	for (UINT at = 0; at < own->pass_count; ++at)
		for (UINT index = 0; index < own->passes[at].list.count; ++index) {
			const effect_state *const state = &own->passes[at].list.states[index];
			current_value value;
			if ((state->operation != OP_VERTEX_SHADER && state->operation != OP_PIXEL_SHADER) || FAILED(resolve(state, 0, &value)))
				continue;
			if (is_shader(value.shape->type) && value.shape->object < self->object_count && self->objects[value.shape->object].size &&
				!*(void *const *)value.data)
				return E_FAIL;
		}
	return D3D_OK;
}

static HRESULT WINAPI effect_next_technique(ID3DXEffect *iface, D3DXHANDLE handle, D3DXHANDLE *out)
{
	const effect *const self = SELF(iface);
	const effect_technique *own = find_technique(self, handle);
	if (!out || (handle && !own))
		return D3DERR_INVALIDCALL;
	for (own = own ? own + 1 : self->techniques; own && own < self->techniques + self->technique_count; ++own)
		if (SUCCEEDED(effect_validate(iface, (D3DXHANDLE)(const void *)own))) {
			*out = (D3DXHANDLE)(const void *)own;
			return D3D_OK;
		}
	*out = NULL;
	return S_FALSE;
}

static BOOL WINAPI effect_uses(ID3DXEffect *iface, D3DXHANDLE handle, D3DXHANDLE technique_handle)
{
	const effect *const self = SELF(iface);
	const parameter *const wanted = find_parameter(self, handle);
	const effect_technique *const own = find_technique(self, technique_handle);
	if (!wanted || !own)
		return FALSE;
	for (UINT at = 0; at < own->pass_count; ++at)
		for (UINT index = 0; index < own->passes[at].list.count; ++index) {
			const effect_state *const state = &own->passes[at].list.states[index];
			current_value value;
			if (state->referenced == wanted->top || program_uses(state->program, wanted->top))
				return TRUE;
			if (SUCCEEDED(resolve(state, 0, &value)) && is_shader(value.shape->type) && value.shape->object < self->object_count &&
				program_uses(self->objects[value.shape->object].program, wanted->top))
				return TRUE;
		}
	return FALSE;
}

/* What the technique is about to change is kept by a block of states made from the changes themselves. */
static void keep_states(effect *self, DWORD flags)
{
	effect_technique *const own = self->technique;
	const state_target to = {self->device, NULL};
	flags &= D3DXFX_DONOTSAVESHADERSTATE | D3DXFX_DONOTSAVESAMPLERSTATE;
	if (own->saved && own->saved_flags != flags) {
		IDirect3DStateBlock9_Release(own->saved);
		own->saved = NULL;
	}
	if (!own->saved) {
		if (FAILED(IDirect3DDevice9_BeginStateBlock(self->device)))
			return;
		for (UINT index = 0; index < own->pass_count; ++index)
			apply_pass(self, &to, &own->passes[index], flags, 0);
		if (FAILED(IDirect3DDevice9_EndStateBlock(self->device, &own->saved)))
			own->saved = NULL;
		own->saved_flags = flags;
	}
	if (own->saved)
		IDirect3DStateBlock9_Capture(own->saved);
}

static HRESULT WINAPI effect_begin(ID3DXEffect *iface, UINT *passes, DWORD flags)
{
	effect *const self = SELF(iface);
	if (!self->technique)
		return D3DERR_INVALIDCALL;
	self->begin_flags = flags;
	if (!self->manager && !(flags & D3DXFX_DONOTSAVESTATE))
		keep_states(self, flags);
	self->started = TRUE;
	if (passes)
		*passes = self->technique->pass_count;
	return D3D_OK;
}

static HRESULT WINAPI effect_begin_pass(ID3DXEffect *iface, UINT index)
{
	effect *const self = SELF(iface);
	const state_target to = {self->device, self->manager};
	if (!self->started || !self->technique || index >= self->technique->pass_count || self->pass)
		return D3DERR_INVALIDCALL;
	self->pass = &self->technique->passes[index];
	const HRESULT result = apply_pass(self, &to, self->pass, 0, 0);
	self->pass->applied = next_change();
	return result;
}

static HRESULT WINAPI effect_commit(ID3DXEffect *iface)
{
	effect *const self = SELF(iface);
	const state_target to = {self->device, self->manager};
	if (!self->pass)
		return D3D_OK;
	const HRESULT result = apply_pass(self, &to, self->pass, 0, self->pass->applied);
	self->pass->applied = next_change();
	return result;
}

static HRESULT WINAPI effect_end_pass(ID3DXEffect *iface)
{
	effect *const self = SELF(iface);
	if (!self->pass)
		return D3DERR_INVALIDCALL;
	self->pass = NULL;
	return D3D_OK;
}

static HRESULT WINAPI effect_end(ID3DXEffect *iface)
{
	effect *const self = SELF(iface);
	if (!self->started)
		return D3D_OK;
	if (!self->manager && !(self->begin_flags & D3DXFX_DONOTSAVESTATE) && self->technique->saved)
		IDirect3DStateBlock9_Apply(self->technique->saved);
	self->started = FALSE;
	self->pass = NULL;
	return D3D_OK;
}

static HRESULT WINAPI effect_get_device(ID3DXEffect *iface, IDirect3DDevice9 **out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = SELF(iface)->device;
	IDirect3DDevice9_AddRef(*out);
	return D3D_OK;
}

/* Blocks of states do not outlive a device's reset. */
static HRESULT WINAPI effect_lost(ID3DXEffect *iface)
{
	effect *const self = SELF(iface);
	for (UINT index = 0; index < self->technique_count; ++index) {
		if (self->techniques[index].saved)
			IDirect3DStateBlock9_Release(self->techniques[index].saved);
		self->techniques[index].saved = NULL;
	}
	return D3D_OK;
}

static HRESULT WINAPI effect_reset(ID3DXEffect *iface)
{
	(void)iface;
	return D3D_OK;
}

static HRESULT WINAPI effect_set_manager(ID3DXEffect *iface, ID3DXEffectStateManager *manager)
{
	effect *const self = SELF(iface);
	if (manager)
		manager->lpVtbl->AddRef(manager);
	if (self->manager)
		self->manager->lpVtbl->Release(self->manager);
	self->manager = manager;
	return D3D_OK;
}

static HRESULT WINAPI effect_get_manager(ID3DXEffect *iface, ID3DXEffectStateManager **out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = SELF(iface)->manager;
	if (*out)
		(*out)->lpVtbl->AddRef(*out);
	return D3D_OK;
}

/* ---- blocks of values ---- */

static void free_block(parameter_block *own)
{
	for (block_entry *each = own->entries; each;) {
		block_entry *const next = each->next;
		drop_value(each->target, each->data);
		FREE(each);
		each = next;
	}
	FREE(own);
}

static HRESULT WINAPI effect_begin_block(ID3DXEffect *iface)
{
	effect *const self = SELF(iface);
	if (self->recording)
		return D3DERR_INVALIDCALL;
	self->recording = ALLOC(sizeof *self->recording);
	if (!self->recording)
		return E_OUTOFMEMORY;
	memcpy(self->recording->mark, block_mark, MARK_SIZE);
	return D3D_OK;
}

static D3DXHANDLE WINAPI effect_end_block(ID3DXEffect *iface)
{
	effect *const self = SELF(iface);
	parameter_block *const own = self->recording;
	if (!own)
		return NULL;
	self->recording = NULL;
	own->next = self->blocks;
	self->blocks = own;
	return (D3DXHANDLE)(const void *)own;
}

static parameter_block **find_block(effect *self, D3DXHANDLE handle)
{
	for (parameter_block **at = &self->blocks; *at; at = &(*at)->next)
		if ((D3DXHANDLE)(const void *)*at == handle)
			return at;
	return NULL;
}

static HRESULT WINAPI effect_apply_block(ID3DXEffect *iface, D3DXHANDLE handle)
{
	effect *const self = SELF(iface);
	parameter_block **const at = find_block(self, handle);
	if (!at || self->recording)
		return D3DERR_INVALIDCALL;
	for (const block_entry *each = (*at)->entries; each; each = each->next)
		keep_value(each->target, writable(self, each->target), each->data);
	return D3D_OK;
}

static HRESULT WINAPI effect_delete_block(ID3DXEffect *iface, D3DXHANDLE handle)
{
	parameter_block **const at = find_block(SELF(iface), handle);
	if (!at)
		return D3DERR_INVALIDCALL;
	parameter_block *const own = *at;
	*at = own->next;
	free_block(own);
	return D3D_OK;
}

static HRESULT WINAPI effect_clone(ID3DXEffect *iface, IDirect3DDevice9 *device, ID3DXEffect **out)
{
	const effect *const self = SELF(iface);
	if (!out || !device || self->flags & D3DXFX_NOT_CLONEABLE)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	effect *const own = ALLOC(sizeof *own);
	if (!own)
		return E_OUTOFMEMORY;
	const HRESULT result = start_effect(own, device, self->file, self->file_size, self->flags, self->pool, (const char *const *)self->skipped,
		self->skipped_count);
	if (FAILED(result))
		return result;
	for (UINT index = 0; index < own->parameter_count; ++index) {
		parameter *const to = &own->parameters[index];
		if (to->block != self->parameters[index].block && !is_shader(to->type) && !is_sampler(to->type))
			keep_value(to, writable(own, to), self->parameters[index].data);
	}
	if (self->technique)
		own->technique = own->techniques + (self->technique - self->techniques);
	*out = &own->iface.effect;
	return D3D_OK;
}

/* Bytes as the registers hold them: each row or vector has four numbers there, however many the parameter has. */
static HRESULT WINAPI effect_set_raw(ID3DXEffect *iface, D3DXHANDLE handle, const void *data, UINT offset, UINT size)
{
	effect *const self = SELF(iface);
	parameter *const own = find_parameter(self, handle);
	if (!own || !data || own->class > D3DXPC_MATRIX_COLUMNS || !own->columns || offset % 4 || size % 4)
		return D3DERR_INVALIDCALL;
	DWORD *const to = writable(self, own);
	if (!to)
		return E_OUTOFMEMORY;
	const BOOL loose = own->class == D3DXPC_SCALAR && !own->elements;
	for (UINT index = 0; index < size / 4; ++index) {
		const UINT number = offset / 4 + index, row = number / 4, column = number % 4;
		const UINT place = loose ? number : row * own->columns + column;
		if ((loose || column < own->columns) && place < own->bytes / 4)
			to[place] = ((const DWORD *)data)[index];
	}
	return D3D_OK;
}

void base_free(effect *self)
{
	while (self->blocks) {
		parameter_block *const next = self->blocks->next;
		free_block(self->blocks);
		self->blocks = next;
	}
	if (self->recording)
		free_block(self->recording);
	unload_effect(self);
	for (UINT index = 0; self->skipped && index < self->skipped_count; ++index)
		FREE(self->skipped[index]);
	FREE(self->skipped);
	if (self->manager)
		self->manager->lpVtbl->Release(self->manager);
	if (self->text)
		ID3DXBuffer_Release(self->text);
	if (self->device)
		IDirect3DDevice9_Release(self->device);
	FREE(self->file);
	FREE(self);
}

HRESULT start_effect(effect *self, IDirect3DDevice9 *device, const void *file, UINT size, UINT flags, effect_pool *pool, const char *const *skipped, UINT count)
{
	static ID3DXEffectVtbl methods = {.GetPool = effect_get_pool, .SetTechnique = effect_set_technique, .GetCurrentTechnique = effect_technique_now,
		.ValidateTechnique = effect_validate, .FindNextValidTechnique = effect_next_technique, .IsParameterUsed = effect_uses, .Begin = effect_begin,
		.BeginPass = effect_begin_pass, .CommitChanges = effect_commit, .EndPass = effect_end_pass, .End = effect_end, .GetDevice = effect_get_device,
		.OnLostDevice = effect_lost, .OnResetDevice = effect_reset, .SetStateManager = effect_set_manager, .GetStateManager = effect_get_manager,
		.BeginParameterBlock = effect_begin_block, .EndParameterBlock = effect_end_block, .ApplyParameterBlock = effect_apply_block,
		.DeleteParameterBlock = effect_delete_block, .CloneEffect = effect_clone, .SetRawValue = effect_set_raw};
	/* The first methods are those that every kind of effect has. */
	memcpy(&methods, &base_methods, sizeof base_methods);
	self->iface.effect.lpVtbl = &methods;
	self->references = 1;
	self->flags = flags;
	self->device = device;
	if (device)
		IDirect3DDevice9_AddRef(device);
	HRESULT result = D3D_OK;
	self->file = ALLOC(MAX(size, 1));
	self->skipped = count ? ALLOC(count * sizeof *self->skipped) : NULL;
	if (!self->file || (count && !self->skipped))
		result = E_OUTOFMEMORY;
	for (UINT index = 0; SUCCEEDED(result) && index < count; ++index) {
		const size_t length = strlen(skipped[index]) + 1;
		self->skipped[index] = ALLOC(length);
		if (!self->skipped[index])
			result = E_OUTOFMEMORY;
		else
			memcpy(self->skipped[self->skipped_count++], skipped[index], length);
	}
	if (SUCCEEDED(result)) {
		memcpy(self->file, file, size);
		self->file_size = size;
		result = load_effect(self, pool);
	}
	if (FAILED(result))
		base_free(self);
	return result;
}
