/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* State blocks: the parts of a device's state a mask names, kept to be put back. */
#include "effect.h"

enum { VIEWS = D3D10_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, SAMPLERS = D3D10_COMMONSHADER_SAMPLER_SLOT_COUNT,
	BUFFERS = D3D10_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT, INPUTS = D3D10_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT, TARGETS = D3D10_SIMULTANEOUS_RENDER_TARGET_COUNT,
	PORTS = D3D10_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE };

typedef struct {
	ID3D10SamplerState *samplers[SAMPLERS];
	ID3D10ShaderResourceView *views[VIEWS];
	ID3D10Buffer *buffers[BUFFERS];
} stage_state;

/* Objects come first, so that they can be let go together. */
typedef struct {
	ID3D10VertexShader *vertex;
	ID3D10GeometryShader *geometry;
	ID3D10PixelShader *pixel;
	stage_state stages[STAGES];
	ID3D10Buffer *inputs[INPUTS], *indices, *outputs[D3D10_SO_BUFFER_SLOT_COUNT];
	ID3D10InputLayout *layout;
	ID3D10RenderTargetView *targets[TARGETS];
	ID3D10DepthStencilView *depth_target;
	ID3D10DepthStencilState *depth;
	ID3D10BlendState *blend;
	ID3D10RasterizerState *raster;
	ID3D10Predicate *predicate;
} kept_objects;

typedef struct {
	kept_objects objects;
	UINT strides[INPUTS], offsets[INPUTS], index_offset, output_offsets[D3D10_SO_BUFFER_SLOT_COUNT], reference, sample_mask, viewport_count, scissor_count;
	DXGI_FORMAT index_format;
	D3D10_PRIMITIVE_TOPOLOGY topology;
	float factor[4];
	D3D10_VIEWPORT viewports[PORTS];
	D3D10_RECT scissors[PORTS];
	BOOL predicate_value;
} kept_state;

typedef struct {
	ID3D10StateBlock iface;
	LONG references;
	ID3D10Device *device;
	D3D10_STATE_BLOCK_MASK mask;
	kept_state kept;
} state_block_object;

static void let_go(state_block_object *self)
{
	IUnknown **const objects = (IUnknown **)&self->kept.objects;
	for (size_t index = 0; index < sizeof self->kept.objects / sizeof *objects; ++index)
		if (objects[index])
			CALL(objects[index], Release);
	memset(&self->kept, 0, sizeof self->kept);
}

static HRESULT WINAPI block_query(ID3D10StateBlock *iface, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_ID3D10StateBlock) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	CALL(iface, AddRef);
	return S_OK;
}

static ULONG WINAPI block_add(ID3D10StateBlock *iface)
{
	return InterlockedIncrement(&((state_block_object *)iface)->references);
}

static ULONG WINAPI block_release(ID3D10StateBlock *iface)
{
	state_block_object *const self = (state_block_object *)iface;
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		let_go(self);
		CALL(self->device, Release);
		FREE(self);
	}
	return left;
}

/* Does something for every place of a kind the mask names. */
#define FOR_PLACES(field, count, action) \
	for (UINT place = 0; place < (count); ++place) \
		if (mask->field[place / 8] & 1 << place % 8) \
			action;

/* The three stages say the same with other methods: what is Get in one direction is Set in the other. */
#define STAGE(prefix, stage, direction, shader) \
	if (mask->prefix) \
		CALL(device, prefix##direction##Shader, shader); \
	FOR_PLACES(prefix##Samplers, SAMPLERS, CALL(device, prefix##direction##Samplers, place, 1, &kept->objects.stages[stage].samplers[place])) \
	FOR_PLACES(prefix##ShaderResources, VIEWS, CALL(device, prefix##direction##ShaderResources, place, 1, &kept->objects.stages[stage].views[place])) \
	FOR_PLACES(prefix##ConstantBuffers, BUFFERS, CALL(device, prefix##direction##ConstantBuffers, place, 1, &kept->objects.stages[stage].buffers[place]))

static HRESULT WINAPI block_capture(ID3D10StateBlock *iface)
{
	state_block_object *const self = (state_block_object *)iface;
	const D3D10_STATE_BLOCK_MASK *const mask = &self->mask;
	kept_state *const kept = &self->kept;
	ID3D10Device *const device = self->device;
	let_go(self);
	STAGE(VS, STAGE_VERTEX, Get, &kept->objects.vertex)
	STAGE(GS, STAGE_GEOMETRY, Get, &kept->objects.geometry)
	STAGE(PS, STAGE_PIXEL, Get, &kept->objects.pixel)
	FOR_PLACES(IAVertexBuffers, INPUTS, CALL(device, IAGetVertexBuffers, place, 1, &kept->objects.inputs[place], &kept->strides[place], &kept->offsets[place]))
	if (mask->IAIndexBuffer)
		CALL(device, IAGetIndexBuffer, &kept->objects.indices, &kept->index_format, &kept->index_offset);
	if (mask->IAInputLayout)
		CALL(device, IAGetInputLayout, &kept->objects.layout);
	if (mask->IAPrimitiveTopology)
		CALL(device, IAGetPrimitiveTopology, &kept->topology);
	if (mask->OMRenderTargets)
		CALL(device, OMGetRenderTargets, TARGETS, kept->objects.targets, &kept->objects.depth_target);
	if (mask->OMDepthStencilState)
		CALL(device, OMGetDepthStencilState, &kept->objects.depth, &kept->reference);
	if (mask->OMBlendState)
		CALL(device, OMGetBlendState, &kept->objects.blend, kept->factor, &kept->sample_mask);
	if (mask->RSViewports) {
		kept->viewport_count = PORTS;
		CALL(device, RSGetViewports, &kept->viewport_count, kept->viewports);
	}
	if (mask->RSScissorRects) {
		kept->scissor_count = PORTS;
		CALL(device, RSGetScissorRects, &kept->scissor_count, kept->scissors);
	}
	if (mask->RSRasterizerState)
		CALL(device, RSGetState, &kept->objects.raster);
	if (mask->SOBuffers)
		CALL(device, SOGetTargets, D3D10_SO_BUFFER_SLOT_COUNT, kept->objects.outputs, kept->output_offsets);
	if (mask->Predication)
		CALL(device, GetPredication, &kept->objects.predicate, &kept->predicate_value);
	return S_OK;
}

static HRESULT WINAPI block_apply(ID3D10StateBlock *iface)
{
	state_block_object *const self = (state_block_object *)iface;
	const D3D10_STATE_BLOCK_MASK *const mask = &self->mask;
	const kept_state *const kept = &self->kept;
	ID3D10Device *const device = self->device;
	/* What was drawn to may be read from next, and the other way around: the targets go first. */
	if (mask->OMRenderTargets)
		CALL(device, OMSetRenderTargets, TARGETS, kept->objects.targets, kept->objects.depth_target);
	if (mask->SOBuffers)
		CALL(device, SOSetTargets, D3D10_SO_BUFFER_SLOT_COUNT, kept->objects.outputs, kept->output_offsets);
	STAGE(VS, STAGE_VERTEX, Set, kept->objects.vertex)
	STAGE(GS, STAGE_GEOMETRY, Set, kept->objects.geometry)
	STAGE(PS, STAGE_PIXEL, Set, kept->objects.pixel)
	FOR_PLACES(IAVertexBuffers, INPUTS, CALL(device, IASetVertexBuffers, place, 1, &kept->objects.inputs[place], &kept->strides[place], &kept->offsets[place]))
	if (mask->IAIndexBuffer)
		CALL(device, IASetIndexBuffer, kept->objects.indices, kept->index_format, kept->index_offset);
	if (mask->IAInputLayout)
		CALL(device, IASetInputLayout, kept->objects.layout);
	if (mask->IAPrimitiveTopology)
		CALL(device, IASetPrimitiveTopology, kept->topology);
	if (mask->OMDepthStencilState)
		CALL(device, OMSetDepthStencilState, kept->objects.depth, kept->reference);
	if (mask->OMBlendState)
		CALL(device, OMSetBlendState, kept->objects.blend, kept->factor, kept->sample_mask);
	if (mask->RSViewports)
		CALL(device, RSSetViewports, kept->viewport_count, kept->viewports);
	if (mask->RSScissorRects)
		CALL(device, RSSetScissorRects, kept->scissor_count, kept->scissors);
	if (mask->RSRasterizerState)
		CALL(device, RSSetState, kept->objects.raster);
	if (mask->Predication)
		CALL(device, SetPredication, kept->objects.predicate, kept->predicate_value);
	return S_OK;
}

static HRESULT WINAPI block_let_go(ID3D10StateBlock *iface)
{
	let_go((state_block_object *)iface);
	return S_OK;
}

static HRESULT WINAPI block_device(ID3D10StateBlock *iface, ID3D10Device **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((state_block_object *)iface)->device;
	CALL(*out, AddRef);
	return S_OK;
}

static const ID3D10StateBlockVtbl block_methods = {.QueryInterface = block_query, .AddRef = block_add, .Release = block_release, .Capture = block_capture,
	.Apply = block_apply, .ReleaseAllDeviceObjects = block_let_go, .GetDevice = block_device};

HRESULT WINAPI D3D10CreateStateBlock(ID3D10Device *device, D3D10_STATE_BLOCK_MASK *mask, ID3D10StateBlock **out)
{
	if (out)
		*out = NULL;
	if (!device || !mask || !out)
		return E_INVALIDARG;
	state_block_object *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->iface.lpVtbl = (void *)&block_methods;
	self->references = 1;
	self->device = device;
	self->mask = *mask;
	CALL(device, AddRef);
	*out = &self->iface;
	return S_OK;
}
