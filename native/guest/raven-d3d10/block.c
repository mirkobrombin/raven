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
