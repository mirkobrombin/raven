/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Techniques and passes: what they tell of their shaders and how a pass sets the device. */
#include "effect.h"

static pass no_pass = {{(void *)&pass_methods}};
static technique no_technique_kept = {{(void *)&technique_methods}};
technique *const no_technique = &no_technique_kept;

/* ---- passes ---- */

static BOOL WINAPI pass_valid(ID3D10EffectPass *iface)
{
	return ((pass *)iface)->effect != NULL;
}

static const assignment *assigned(const pass *self, UINT state)
{
	for (UINT index = self->assignment_count; index--;)
		if (self->assignments[index].state == state)
			return &self->assignments[index];
	return NULL;
}

/* The object a state is given, as the variable it is in and the place there. */
static variable *object_of(const assignment *from, UINT *element)
{
	*element = 0;
	if (!from || !from->variable || from->source == FROM_CONSTANT)
		return NULL;
	if (from->source == FROM_ELEMENT)
		*element = assignment_element(from);
	return *element < things_of(from->variable) ? from->variable : NULL;
}

static const shader *shader_of(const pass *self, UINT state)
{
	UINT element;
	const variable *const from = object_of(assigned(self, state), &element);
	return from ? &from->at.shaders[element] : NULL;
}

static void pass_numbers(const pass *self, UINT *reference, UINT *mask, float factor[4])
{
	const assignment *own = assigned(self, PASS_REFERENCE);
	if (own)
		assignment_values(own, NUMBER_UINT, reference, 1);
	own = assigned(self, PASS_MASK);
	if (own)
		assignment_values(own, NUMBER_UINT, mask, 1);
	own = assigned(self, PASS_FACTOR);
	if (own)
		assignment_values(own, NUMBER_FLOAT, (UINT *)factor, 4);
}

static HRESULT WINAPI pass_desc(ID3D10EffectPass *iface, D3D10_PASS_DESC *out)
{
	const pass *const self = (pass *)iface;
	if (!self->effect)
		return E_FAIL;
	if (!out)
		return E_INVALIDARG;
	memset(out, 0, sizeof *out);
	out->Name = self->effect->optimized ? NULL : self->name;
	out->Annotations = self->annotation_count;
	const shader *const vertex = shader_of(self, PASS_VERTEX);
	if (vertex && vertex->signature) {
		out->pIAInputSignature = CALL(vertex->signature, GetBufferPointer);
		out->IAInputSignatureSize = CALL(vertex->signature, GetBufferSize);
	}
	pass_numbers(self, &out->StencilRef, &out->SampleMask, out->BlendFactor);
	return S_OK;
}

static HRESULT pass_shader(const pass *self, UINT state, D3D10_PASS_SHADER_DESC *out)
{
	UINT element;
	if (!self->effect)
		return E_FAIL;
	if (!out)
		return E_INVALIDARG;
	variable *const from = object_of(assigned(self, state), &element);
	out->pShaderVariable = (ID3D10EffectShaderVariable *)(from ? from : no_variable(KIND_SHADER));
	out->ShaderIndex = element;
	return S_OK;
}

static HRESULT WINAPI pass_vertex(ID3D10EffectPass *iface, D3D10_PASS_SHADER_DESC *out)
{
	return pass_shader((pass *)iface, PASS_VERTEX, out);
}

static HRESULT WINAPI pass_geometry(ID3D10EffectPass *iface, D3D10_PASS_SHADER_DESC *out)
{
	return pass_shader((pass *)iface, PASS_GEOMETRY, out);
}

static HRESULT WINAPI pass_pixel(ID3D10EffectPass *iface, D3D10_PASS_SHADER_DESC *out)
{
	return pass_shader((pass *)iface, PASS_PIXEL, out);
}

static ID3D10EffectVariable *WINAPI pass_annotation(ID3D10EffectPass *iface, UINT index)
{
	const pass *const self = (pass *)iface;
	return &(index < self->annotation_count ? &self->annotations[index] : no_variable(KIND_NONE))->iface;
}

static ID3D10EffectVariable *annotation_named(variable *list, UINT count, const char *name)
{
	for (UINT index = 0; name && index < count; ++index)
		if (list[index].name && !strcmp(list[index].name, name))
			return &list[index].iface;
	return &no_variable(KIND_NONE)->iface;
}

static ID3D10EffectVariable *WINAPI pass_annotation_named(ID3D10EffectPass *iface, const char *name)
{
	return annotation_named(((pass *)iface)->annotations, ((pass *)iface)->annotation_count, name);
}

/* The three stages set the same things through methods of the same form. */
typedef struct {
	void (WINAPI *buffers)(ID3D10Device *device, UINT slot, UINT count, ID3D10Buffer *const *buffers);
	void (WINAPI *views)(ID3D10Device *device, UINT slot, UINT count, ID3D10ShaderResourceView *const *views);
	void (WINAPI *samplers)(ID3D10Device *device, UINT slot, UINT count, ID3D10SamplerState *const *samplers);
} stage_methods;

static stage_methods methods_of(ID3D10Device *device, enum stage stage)
{
	const ID3D10DeviceVtbl *const own = device->lpVtbl;
	const stage_methods all[STAGES] = {{own->VSSetConstantBuffers, own->VSSetShaderResources, own->VSSetSamplers},
		{own->GSSetConstantBuffers, own->GSSetShaderResources, own->GSSetSamplers}, {own->PSSetConstantBuffers, own->PSSetShaderResources, own->PSSetSamplers}};
	return all[stage];
}

static HRESULT apply_binding(ID3D10Device *device, const stage_methods *stage, const binding *own)
{
	variable *const from = own->variable;
	HRESULT result = S_OK;
	if (from->kind == KIND_BUFFER) {
		buffer_data *const data = from->at.buffer;
		result = buffer_flush(from);
		if (own->kind == D3D10_SIT_CBUFFER)
			stage->buffers(device, own->slot, 1, data->given ? &data->given : &data->own);
		else
			stage->views(device, own->slot, 1, data->given_view ? &data->given_view : &data->own_view);
		return result;
	}
	for (UINT index = 0; SUCCEEDED(result) && index < own->count && own->element + index < things_of(from); ++index) {
		const UINT element = own->element + index;
		if (from->kind == KIND_SAMPLER) {
			result = state_make(from, &from->at.states[element]);
			stage->samplers(device, own->slot + index, 1, (ID3D10SamplerState **)&from->at.states[element].object);
		} else if (from->kind == KIND_RESOURCE) {
			stage->views(device, own->slot + index, 1, (ID3D10ShaderResourceView **)&from->at.objects[element]);
		}
	}
	return result;
}

static HRESULT apply_shader(const pass *self, UINT state, enum stage stage)
{
	ID3D10Device *const device = self->effect->device;
	const assignment *const from = assigned(self, state);
	HRESULT result = S_OK;
	if (!from)
		return S_OK;
	const shader *const own = shader_of(self, state);
	const stage_methods methods = methods_of(device, stage);
	for (UINT index = 0; own && SUCCEEDED(result) && index < own->binding_count; ++index)
		result = apply_binding(device, &methods, &own->bindings[index]);
	IUnknown *const object = own ? own->object : NULL;
	if (stage == STAGE_VERTEX)
		CALL(device, VSSetShader, (ID3D10VertexShader *)object);
	else if (stage == STAGE_GEOMETRY)
		CALL(device, GSSetShader, (ID3D10GeometryShader *)object);
	else
		CALL(device, PSSetShader, (ID3D10PixelShader *)object);
	return result;
}

/* A state object made with what its values are now, or none when the pass asks for none. */
static HRESULT object_for(const assignment *from, IUnknown **out)
{
	UINT element;
	variable *const of = object_of(from, &element);
	HRESULT result = S_OK;
	*out = NULL;
	if (of) {
		result = state_make(of, &of->at.states[element]);
		*out = of->at.states[element].object;
	}
	return result;
}

static HRESULT apply_states(const pass *self)
{
	ID3D10Device *const device = self->effect->device;
	UINT reference = 0, mask = ~0u;
	float factor[4] = {0};
	IUnknown *object;
	HRESULT result = S_OK;
	pass_numbers(self, &reference, &mask, factor);
	const assignment *own = assigned(self, PASS_BLEND);
	if (own && SUCCEEDED(result = object_for(own, &object)))
		CALL(device, OMSetBlendState, (ID3D10BlendState *)object, factor, mask);
	own = assigned(self, PASS_DEPTH);
	if (own && SUCCEEDED(result) && SUCCEEDED(result = object_for(own, &object)))
		CALL(device, OMSetDepthStencilState, (ID3D10DepthStencilState *)object, reference);
	own = assigned(self, PASS_RASTER);
	if (own && SUCCEEDED(result) && SUCCEEDED(result = object_for(own, &object)))
		CALL(device, RSSetState, (ID3D10RasterizerState *)object);
	return result;
}

static void apply_targets(const pass *self)
{
	ID3D10Device *const device = self->effect->device;
	ID3D10RenderTargetView *targets[D3D10_SIMULTANEOUS_RENDER_TARGET_COUNT] = {NULL};
	ID3D10DepthStencilView *depth = NULL;
	UINT count = 0, element;
	BOOL any = FALSE;
	for (UINT index = 0; index < self->assignment_count; ++index) {
		const assignment *const own = &self->assignments[index];
		const variable *const from = object_of(own, &element);
		if (own->state == PASS_TARGET && own->index < COUNT(targets)) {
			targets[own->index] = from ? (ID3D10RenderTargetView *)from->at.objects[element] : NULL;
			count = MAX(count, own->index + 1);
			any = TRUE;
		} else if (own->state == PASS_DEPTH_TARGET) {
			depth = from ? (ID3D10DepthStencilView *)from->at.objects[element] : NULL;
			any = TRUE;
		} else if (own->state == PASS_MIPS && from && from->kind == KIND_RESOURCE && from->at.objects[element]) {
			CALL(device, GenerateMips, (ID3D10ShaderResourceView *)from->at.objects[element]);
		}
	}
	if (any)
		CALL(device, OMSetRenderTargets, count, targets, depth);
}

static HRESULT WINAPI pass_apply(ID3D10EffectPass *iface, UINT flags)
{
	const pass *const self = (pass *)iface;
	(void)flags;
	if (!self->effect)
		return E_FAIL;
	apply_targets(self);
	HRESULT result = apply_states(self);
	if (SUCCEEDED(result))
		result = apply_shader(self, PASS_VERTEX, STAGE_VERTEX);
	if (SUCCEEDED(result))
		result = apply_shader(self, PASS_GEOMETRY, STAGE_GEOMETRY);
	if (SUCCEEDED(result))
		result = apply_shader(self, PASS_PIXEL, STAGE_PIXEL);
	return result;
}

static HRESULT WINAPI pass_mask(ID3D10EffectPass *iface, D3D10_STATE_BLOCK_MASK *mask)
{
	static const struct {
		UINT state;
		D3D10_DEVICE_STATE_TYPES shader, samplers, views, buffers;
	} stages[] = {{PASS_VERTEX, D3D10_DST_VS, D3D10_DST_VS_SAMPLERS, D3D10_DST_VS_SHADER_RESOURCES, D3D10_DST_VS_CONSTANT_BUFFERS},
		{PASS_GEOMETRY, D3D10_DST_GS, D3D10_DST_GS_SAMPLERS, D3D10_DST_GS_SHADER_RESOURCES, D3D10_DST_GS_CONSTANT_BUFFERS},
		{PASS_PIXEL, D3D10_DST_PS, D3D10_DST_PS_SAMPLERS, D3D10_DST_PS_SHADER_RESOURCES, D3D10_DST_PS_CONSTANT_BUFFERS}};
	const pass *const self = (pass *)iface;
	if (!self->effect)
		return E_FAIL;
	if (!mask)
		return E_INVALIDARG;
	for (size_t stage = 0; stage < COUNT(stages); ++stage) {
		if (!assigned(self, stages[stage].state))
			continue;
		const shader *const own = shader_of(self, stages[stage].state);
		D3D10StateBlockMaskEnableCapture(mask, stages[stage].shader, 0, 1);
		for (UINT index = 0; own && index < own->binding_count; ++index) {
			const binding *const part = &own->bindings[index];
			D3D10StateBlockMaskEnableCapture(mask, part->kind == D3D10_SIT_CBUFFER ? stages[stage].buffers : part->variable->kind == KIND_SAMPLER ?
				stages[stage].samplers : stages[stage].views, part->slot, part->count);
		}
	}
	if (assigned(self, PASS_BLEND))
		D3D10StateBlockMaskEnableCapture(mask, D3D10_DST_OM_BLEND_STATE, 0, 1);
	if (assigned(self, PASS_DEPTH))
		D3D10StateBlockMaskEnableCapture(mask, D3D10_DST_OM_DEPTH_STENCIL_STATE, 0, 1);
	if (assigned(self, PASS_RASTER))
		D3D10StateBlockMaskEnableCapture(mask, D3D10_DST_RS_RASTERIZER_STATE, 0, 1);
	return S_OK;
}

const ID3D10EffectPassVtbl pass_methods = {.IsValid = pass_valid, .GetDesc = pass_desc, .GetVertexShaderDesc = pass_vertex, .GetGeometryShaderDesc = pass_geometry,
	.GetPixelShaderDesc = pass_pixel, .GetAnnotationByIndex = pass_annotation, .GetAnnotationByName = pass_annotation_named, .Apply = pass_apply,
	.ComputeStateBlockMask = pass_mask};

/* ---- techniques ---- */

static BOOL WINAPI technique_valid(ID3D10EffectTechnique *iface)
{
	return ((technique *)iface)->effect != NULL;
}

static HRESULT WINAPI technique_desc(ID3D10EffectTechnique *iface, D3D10_TECHNIQUE_DESC *out)
{
	const technique *const self = (technique *)iface;
	if (!self->effect)
		return E_FAIL;
	if (!out)
		return E_INVALIDARG;
	out->Name = self->effect->optimized ? NULL : self->name;
	out->Passes = self->pass_count;
	out->Annotations = self->annotation_count;
	return S_OK;
}

static ID3D10EffectVariable *WINAPI technique_annotation(ID3D10EffectTechnique *iface, UINT index)
{
	const technique *const self = (technique *)iface;
	return &(index < self->annotation_count ? &self->annotations[index] : no_variable(KIND_NONE))->iface;
}

static ID3D10EffectVariable *WINAPI technique_annotation_named(ID3D10EffectTechnique *iface, const char *name)
{
	return annotation_named(((technique *)iface)->annotations, ((technique *)iface)->annotation_count, name);
}

static ID3D10EffectPass *WINAPI technique_pass(ID3D10EffectTechnique *iface, UINT index)
{
	const technique *const self = (technique *)iface;
	return &(index < self->pass_count ? &self->passes[index] : &no_pass)->iface;
}

static ID3D10EffectPass *WINAPI technique_pass_named(ID3D10EffectTechnique *iface, const char *name)
{
	const technique *const self = (technique *)iface;
	for (UINT index = 0; name && index < self->pass_count; ++index)
		if (self->passes[index].name && !strcmp(self->passes[index].name, name))
			return &self->passes[index].iface;
	return &no_pass.iface;
}

static HRESULT WINAPI technique_mask(ID3D10EffectTechnique *iface, D3D10_STATE_BLOCK_MASK *mask)
{
	const technique *const self = (technique *)iface;
	if (!self->effect)
		return E_FAIL;
	for (UINT index = 0; index < self->pass_count; ++index) {
		const HRESULT result = pass_mask(&self->passes[index].iface, mask);
		if (FAILED(result))
			return result;
	}
	return S_OK;
}

const ID3D10EffectTechniqueVtbl technique_methods = {.IsValid = technique_valid, .GetDesc = technique_desc, .GetAnnotationByIndex = technique_annotation,
	.GetAnnotationByName = technique_annotation_named, .GetPassByIndex = technique_pass, .GetPassByName = technique_pass_named,
	.ComputeStateBlockMask = technique_mask};
