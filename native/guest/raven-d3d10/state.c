/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* States: what the assignments of effects are about, the values they give and the objects of the device made of them. */
#include "effect.h"

enum takes { TAKES_OBJECT, TAKES_UINT, TAKES_BYTE, TAKES_BOOL, TAKES_FLOAT, TAKES_COLOR };

typedef struct {
	BYTE owner, takes, offset;
} state_kind;

#define RASTER(field, kind) {OWNER_RASTER, kind, offsetof(D3D10_RASTERIZER_DESC, field)}
#define DEPTH(field, kind) {OWNER_DEPTH, kind, offsetof(D3D10_DEPTH_STENCIL_DESC, field)}
#define BLEND(field, kind) {OWNER_BLEND, kind, offsetof(D3D10_BLEND_DESC, field)}
#define SAMPLER(field, kind) {OWNER_SAMPLER, kind, offsetof(D3D10_SAMPLER_DESC, field)}
#define PASS_OBJECT {OWNER_PASS, TAKES_OBJECT, 0}

/* Every state, at the number compiled effects know it by. */
static const state_kind states[] = {
	PASS_OBJECT, PASS_OBJECT, PASS_OBJECT, PASS_OBJECT, PASS_OBJECT, PASS_OBJECT, PASS_OBJECT, PASS_OBJECT, PASS_OBJECT,
	{OWNER_PASS, TAKES_UINT, 0}, {OWNER_PASS, TAKES_COLOR, 0}, {OWNER_PASS, TAKES_UINT, 0},
	RASTER(FillMode, TAKES_UINT), RASTER(CullMode, TAKES_UINT), RASTER(FrontCounterClockwise, TAKES_BOOL), RASTER(DepthBias, TAKES_UINT),
	RASTER(DepthBiasClamp, TAKES_FLOAT), RASTER(SlopeScaledDepthBias, TAKES_FLOAT), RASTER(DepthClipEnable, TAKES_BOOL), RASTER(ScissorEnable, TAKES_BOOL),
	RASTER(MultisampleEnable, TAKES_BOOL), RASTER(AntialiasedLineEnable, TAKES_BOOL),
	DEPTH(DepthEnable, TAKES_BOOL), DEPTH(DepthWriteMask, TAKES_UINT), DEPTH(DepthFunc, TAKES_UINT), DEPTH(StencilEnable, TAKES_BOOL),
	DEPTH(StencilReadMask, TAKES_BYTE), DEPTH(StencilWriteMask, TAKES_BYTE),
	DEPTH(FrontFace.StencilFailOp, TAKES_UINT), DEPTH(FrontFace.StencilDepthFailOp, TAKES_UINT), DEPTH(FrontFace.StencilPassOp, TAKES_UINT),
	DEPTH(FrontFace.StencilFunc, TAKES_UINT), DEPTH(BackFace.StencilFailOp, TAKES_UINT), DEPTH(BackFace.StencilDepthFailOp, TAKES_UINT),
	DEPTH(BackFace.StencilPassOp, TAKES_UINT), DEPTH(BackFace.StencilFunc, TAKES_UINT),
	BLEND(AlphaToCoverageEnable, TAKES_BOOL), BLEND(BlendEnable, TAKES_BOOL), BLEND(SrcBlend, TAKES_UINT), BLEND(DestBlend, TAKES_UINT), BLEND(BlendOp, TAKES_UINT),
	BLEND(SrcBlendAlpha, TAKES_UINT), BLEND(DestBlendAlpha, TAKES_UINT), BLEND(BlendOpAlpha, TAKES_UINT), BLEND(RenderTargetWriteMask, TAKES_BYTE),
	SAMPLER(Filter, TAKES_UINT), SAMPLER(AddressU, TAKES_UINT), SAMPLER(AddressV, TAKES_UINT), SAMPLER(AddressW, TAKES_UINT), SAMPLER(MipLODBias, TAKES_FLOAT),
	SAMPLER(MaxAnisotropy, TAKES_UINT), SAMPLER(ComparisonFunc, TAKES_UINT), SAMPLER(BorderColor, TAKES_COLOR), SAMPLER(MinLOD, TAKES_FLOAT),
	SAMPLER(MaxLOD, TAKES_FLOAT), {OWNER_SAMPLER, TAKES_OBJECT, 0},
};

BOOL state_takes_object(UINT state)
{
	return state >= COUNT(states) || states[state].takes == TAKES_OBJECT;
}

BOOL state_fits(UINT state, UINT index, enum owner owner)
{
	/* There are eight targets, each with its view, its blending and the channels written. */
	enum { BLEND_ENABLED = 37, CHANNELS_WRITTEN = 44, TARGETS = 8 };
	return state < COUNT(states) && states[state].owner == owner && index < (state == PASS_TARGET || state == BLEND_ENABLED || state == CHANNELS_WRITTEN ? TARGETS : 1);
}

void state_defaults(enum variable_kind kind, state_desc *out)
{
	static const D3D10_DEPTH_STENCILOP_DESC face = {D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP, D3D10_COMPARISON_ALWAYS};
	memset(out, 0, sizeof *out);
	if (kind == KIND_BLEND) {
		const D3D10_BLEND_DESC blend = {FALSE, {FALSE}, D3D10_BLEND_SRC_ALPHA, D3D10_BLEND_INV_SRC_ALPHA, D3D10_BLEND_OP_ADD, D3D10_BLEND_SRC_ALPHA,
			D3D10_BLEND_INV_SRC_ALPHA, D3D10_BLEND_OP_ADD, {15, 15, 15, 15, 15, 15, 15, 15}};
		out->blend = blend;
	} else if (kind == KIND_DEPTH) {
		const D3D10_DEPTH_STENCIL_DESC depth = {TRUE, D3D10_DEPTH_WRITE_MASK_ALL, D3D10_COMPARISON_LESS, FALSE, 0xff, 0xff, face, face};
		out->depth = depth;
	} else if (kind == KIND_RASTER) {
		const D3D10_RASTERIZER_DESC raster = {D3D10_FILL_SOLID, D3D10_CULL_BACK, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
		out->raster = raster;
	} else if (kind == KIND_SAMPLER) {
		const D3D10_SAMPLER_DESC sampler = {D3D10_FILTER_MIN_MAG_MIP_POINT, D3D10_TEXTURE_ADDRESS_WRAP, D3D10_TEXTURE_ADDRESS_WRAP, D3D10_TEXTURE_ADDRESS_WRAP, 0, 16,
			D3D10_COMPARISON_NEVER, {0}, 0, FLT_MAX};
		out->sampler = sampler;
	}
}

UINT assignment_element(const assignment *from)
{
	UINT element = from->element;
	if (from->chooser)
		memcpy(&element, from->chooser->bytes, sizeof element);
	else if (from->expression)
		expression_run(from->expression, &element, 1, NUMBER_UINT);
	return element;
}

/* The numbers an assignment gives, as many as the state takes; a single one stands for all. */
HRESULT assignment_values(const assignment *from, enum number kind, UINT *out, UINT count)
{
	/* Compiled effects number the kinds of constants from one. */
	static const enum number kinds[] = {NUMBER_FLOAT, NUMBER_FLOAT, NUMBER_INT, NUMBER_UINT, NUMBER_BOOL};
	UINT given = 1;
	if (from->source == FROM_EXPRESSION)
		return expression_run(from->expression, out, count, kind);
	if (from->source == FROM_CONSTANT) {
		given = MIN(from->constant[0], count);
		for (UINT index = 0; index < given; ++index) {
			const UINT own = from->constant[1 + 2 * index];
			out[index] = convert_number(from->constant[2 + 2 * index], own < COUNT(kinds) ? kinds[own] : NUMBER_UINT, kind);
		}
	} else {
		const variable *const of = from->variable;
		const UINT element = from->source == FROM_ELEMENT ? assignment_element(from) : 0;
		if (!of->bytes || element >= things_of(of))
			return D3DERR_INVALIDCALL;
		given = MIN(MAX(of->type->columns, 1), count);
		for (UINT index = 0; index < given; ++index) {
			UINT value;
			memcpy(&value, of->bytes + element * of->type->stride + index * sizeof value, sizeof value);
			out[index] = convert_number(value, number_of(of->type->kind), kind);
		}
	}
	for (UINT index = given; index < count; ++index)
		out[index] = given ? out[given - 1] : 0;
	return S_OK;
}

static HRESULT state_describe(const variable *of, const state_block *self, state_desc *out)
{
	state_defaults(of->kind, out);
	for (UINT index = 0; index < self->assignment_count; ++index) {
		const assignment *const own = &self->assignments[index];
		if (state_takes_object(own->state))
			continue;
		const state_kind *const kind = &states[own->state];
		const enum number number = kind->takes >= TAKES_FLOAT ? NUMBER_FLOAT : kind->takes == TAKES_BOOL ? NUMBER_BOOL : NUMBER_UINT;
		const UINT count = kind->takes == TAKES_COLOR ? 4 : 1, size = kind->takes == TAKES_BYTE ? 1 : 4;
		UINT values[4];
		const HRESULT result = assignment_values(own, number, values, count);
		if (FAILED(result))
			return result;
		if (kind->takes == TAKES_BOOL)
			values[0] = values[0] != 0;
		memcpy((BYTE *)out + kind->offset + own->index * size, values, count * size);
	}
	return S_OK;
}

HRESULT state_make(variable *of, state_block *self)
{
	ID3D10Device *const device = of->effect->device;
	state_desc desc;
	HRESULT result;
	if (self->object && !self->changes)
		return S_OK;
	result = state_describe(of, self, &desc);
	if (FAILED(result) || (self->object && !memcmp(&desc, &self->desc, sizeof desc)))
		return result;
	IUnknown *object = NULL;
	if (of->kind == KIND_BLEND)
		result = CALL(device, CreateBlendState, &desc.blend, (ID3D10BlendState **)&object);
	else if (of->kind == KIND_DEPTH)
		result = CALL(device, CreateDepthStencilState, &desc.depth, (ID3D10DepthStencilState **)&object);
	else if (of->kind == KIND_RASTER)
		result = CALL(device, CreateRasterizerState, &desc.raster, (ID3D10RasterizerState **)&object);
	else
		result = CALL(device, CreateSamplerState, &desc.sampler, (ID3D10SamplerState **)&object);
	self->desc = desc;
	if (SUCCEEDED(result)) {
		if (self->object)
			CALL(self->object, Release);
		self->object = object;
	}
	return result;
}

static HRESULT state_get(variable *self, UINT index, IUnknown **out)
{
	if (out)
		*out = NULL;
	if (!self->effect)
		return E_FAIL;
	if (!out || index >= things_of(self))
		return D3DERR_INVALIDCALL;
	const HRESULT result = state_make(self, &self->at.states[index]);
	if (SUCCEEDED(result)) {
		*out = self->at.states[index].object;
		CALL(*out, AddRef);
	}
	return result;
}

static HRESULT state_kept(variable *self, UINT index, void *out, size_t size)
{
	state_desc desc;
	if (!self->effect)
		return E_FAIL;
	if (!out || index >= things_of(self))
		return D3DERR_INVALIDCALL;
	const HRESULT result = state_describe(self, &self->at.states[index], &desc);
	if (SUCCEEDED(result))
		memcpy(out, &desc, size);
	return result;
}

#define STATE_METHODS(name, interface_type, object_type, desc_type) \
	static HRESULT WINAPI name##_get(interface_type *iface, UINT index, object_type **out) \
	{ \
		return state_get((variable *)iface, index, (IUnknown **)out); \
	} \
	static HRESULT WINAPI name##_kept(interface_type *iface, UINT index, desc_type *out) \
	{ \
		return state_kept((variable *)iface, index, out, sizeof *out); \
	}
STATE_METHODS(blend, ID3D10EffectBlendVariable, ID3D10BlendState, D3D10_BLEND_DESC)
STATE_METHODS(depth, ID3D10EffectDepthStencilVariable, ID3D10DepthStencilState, D3D10_DEPTH_STENCIL_DESC)
STATE_METHODS(raster, ID3D10EffectRasterizerVariable, ID3D10RasterizerState, D3D10_RASTERIZER_DESC)
STATE_METHODS(sampler, ID3D10EffectSamplerVariable, ID3D10SamplerState, D3D10_SAMPLER_DESC)

const ID3D10EffectBlendVariableVtbl blend_methods = {VARIABLE_METHODS, .GetBlendState = blend_get, .GetBackingStore = blend_kept};
const ID3D10EffectDepthStencilVariableVtbl depth_methods = {VARIABLE_METHODS, .GetDepthStencilState = depth_get, .GetBackingStore = depth_kept};
const ID3D10EffectRasterizerVariableVtbl raster_methods = {VARIABLE_METHODS, .GetRasterizerState = raster_get, .GetBackingStore = raster_kept};
const ID3D10EffectSamplerVariableVtbl sampler_methods = {VARIABLE_METHODS, .GetSampler = sampler_get, .GetBackingStore = sampler_kept};
