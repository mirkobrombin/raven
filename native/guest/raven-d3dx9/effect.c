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
