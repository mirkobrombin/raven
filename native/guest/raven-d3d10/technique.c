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
