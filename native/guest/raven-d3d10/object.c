/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Variables that are objects of the device: views, shaders and states. */
#include "effect.h"

/* ---- views ---- */

static HRESULT set_objects(variable *self, IUnknown *const *objects, UINT first, UINT count)
{
	if (!self->effect)
		return E_FAIL;
	if (!objects)
		return E_INVALIDARG;
	for (UINT index = first; count-- && index < things_of(self); ++index, ++objects) {
		if (*objects)
			CALL(*objects, AddRef);
		if (self->at.objects[index])
			CALL(self->at.objects[index], Release);
		self->at.objects[index] = *objects;
	}
	return S_OK;
}

static HRESULT get_objects(const variable *self, IUnknown **out, UINT first, UINT count)
{
	if (!self->effect)
		return E_FAIL;
	if (!out)
		return E_INVALIDARG;
	for (UINT index = first; count-- && index < things_of(self); ++index, ++out) {
		*out = self->at.objects[index];
		if (*out)
			CALL(*out, AddRef);
	}
	return S_OK;
}

#define VIEW_METHODS(name, interface_type, view_type) \
	static HRESULT WINAPI name##_set(interface_type *iface, view_type *view) \
	{ \
		return set_objects((variable *)iface, (IUnknown **)&view, 0, 1); \
	} \
	static HRESULT WINAPI name##_get(interface_type *iface, view_type **out) \
	{ \
		return get_objects((variable *)iface, (IUnknown **)out, 0, 1); \
	} \
	static HRESULT WINAPI name##_set_all(interface_type *iface, view_type **views, UINT first, UINT count) \
	{ \
		return set_objects((variable *)iface, (IUnknown **)views, first, count); \
	} \
	static HRESULT WINAPI name##_get_all(interface_type *iface, view_type **out, UINT first, UINT count) \
	{ \
		return get_objects((variable *)iface, (IUnknown **)out, first, count); \
	}
VIEW_METHODS(resource, ID3D10EffectShaderResourceVariable, ID3D10ShaderResourceView)
VIEW_METHODS(target, ID3D10EffectRenderTargetViewVariable, ID3D10RenderTargetView)
VIEW_METHODS(depth_target, ID3D10EffectDepthStencilViewVariable, ID3D10DepthStencilView)

const ID3D10EffectShaderResourceVariableVtbl resource_methods = {VARIABLE_METHODS,
	.SetResource = resource_set, .GetResource = resource_get, .SetResourceArray = resource_set_all, .GetResourceArray = resource_get_all};
const ID3D10EffectRenderTargetViewVariableVtbl target_methods = {VARIABLE_METHODS,
	.SetRenderTarget = target_set, .GetRenderTarget = target_get, .SetRenderTargetArray = target_set_all, .GetRenderTargetArray = target_get_all};
const ID3D10EffectDepthStencilViewVariableVtbl depth_target_methods = {VARIABLE_METHODS,
	.SetDepthStencil = depth_target_set, .GetDepthStencil = depth_target_get, .SetDepthStencilArray = depth_target_set_all,
	.GetDepthStencilArray = depth_target_get_all};

/* ---- shaders ---- */

/* The parts of a compiled shader or effect are found through a table of their places. */
const BYTE *find_part(const void *data, SIZE_T size, const char *name, UINT *length)
{
	enum { COUNT_AT = 28, TABLE_AT = 32 };
	const BYTE *const bytes = data;
	UINT count, whole;
	if (size < TABLE_AT || memcmp(bytes, "DXBC", 4))
		return NULL;
	memcpy(&count, bytes + COUNT_AT, sizeof count);
	memcpy(&whole, bytes + 24, sizeof whole);
	size = MIN(size, whole);
	for (UINT index = 0; index < count && TABLE_AT + (SIZE_T)index * 4 + 4 <= size; ++index) {
		UINT at, own;
		memcpy(&at, bytes + TABLE_AT + index * 4, sizeof at);
		if ((SIZE_T)at + 8 > size)
			return NULL;
		memcpy(&own, bytes + at + 4, sizeof own);
		if (own > size - at - 8)
			return NULL;
		if (!memcmp(bytes + at, name, 4)) {
			*length = own;
			return bytes + at + 8;
		}
	}
	return NULL;
}

/* One entry of a signature, as compiled shaders hold them. */
typedef struct {
	UINT name, index, meaning, kind, place;
	BYTE mask, used, unused[2];
} signature_entry;

static const char *text_in(const BYTE *part, UINT size, UINT at)
{
	return at < size && memchr(part + at, 0, size - at) ? (const char *)part + at : NULL;
}

static UINT signature_count(const shader *self, const char *part)
{
	UINT size, count = 0;
	const BYTE *const at = self->code ? find_part(self->code, self->size, part, &size) : NULL;
	if (at && size >= 8)
		memcpy(&count, at, sizeof count);
	return at && size >= 8 && count <= (size - 8) / sizeof(signature_entry) ? count : 0;
}

static HRESULT signature_desc(const variable *self, UINT which, const char *part, UINT index, D3D10_SIGNATURE_PARAMETER_DESC *out)
{
	signature_entry entry;
	UINT size;
	if (!self->effect)
		return E_FAIL;
	if (which >= things_of(self) || !self->at.shaders[which].code)
		return D3DERR_INVALIDCALL;
	const shader *const own = &self->at.shaders[which];
	if (!out || index >= signature_count(own, part))
		return E_INVALIDARG;
	const BYTE *const at = find_part(own->code, own->size, part, &size);
	memcpy(&entry, at + 8 + index * sizeof entry, sizeof entry);
	out->SemanticName = text_in(at, size, entry.name);
	out->SemanticIndex = entry.index;
	out->Register = entry.place;
	out->SystemValueType = entry.meaning;
	out->ComponentType = entry.kind;
	out->Mask = entry.mask;
	out->ReadWriteMask = entry.used;
	return S_OK;
}

static HRESULT WINAPI shader_input(ID3D10EffectShaderVariable *iface, UINT which, UINT index, D3D10_SIGNATURE_PARAMETER_DESC *out)
{
	return signature_desc((variable *)iface, which, "ISGN", index, out);
}

static HRESULT WINAPI shader_output(ID3D10EffectShaderVariable *iface, UINT which, UINT index, D3D10_SIGNATURE_PARAMETER_DESC *out)
{
	return signature_desc((variable *)iface, which, "OSGN", index, out);
}

static HRESULT WINAPI shader_desc(ID3D10EffectShaderVariable *iface, UINT index, D3D10_EFFECT_SHADER_DESC *out)
{
	const variable *const self = (variable *)iface;
	if (!self->effect)
		return E_FAIL;
	if (!out || index >= things_of(self))
		return D3DERR_INVALIDCALL;
	const shader *const own = &self->at.shaders[index];
	memset(out, 0, sizeof *out);
	/* Nothing is laid out for a pixel shader. */
	out->pInputSignature = own->signature && self->type->kind != D3D10_SVT_PIXELSHADER ? CALL(own->signature, GetBufferPointer) : NULL;
	out->IsInline = own->is_inline;
	out->pBytecode = own->code;
	out->BytecodeLength = own->size;
	out->SODecl = own->outputs;
	out->NumInputSignatureEntries = signature_count(own, "ISGN");
	out->NumOutputSignatureEntries = signature_count(own, "OSGN");
	return S_OK;
}

static HRESULT shader_get(const variable *self, UINT index, enum stage stage, IUnknown **out)
{
	if (out)
		*out = NULL;
	if (!self->effect)
		return E_FAIL;
	if (!out || index >= things_of(self) || self->at.shaders[index].stage != stage)
		return D3DERR_INVALIDCALL;
	*out = self->at.shaders[index].object;
	if (*out)
		CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI shader_vertex(ID3D10EffectShaderVariable *iface, UINT index, ID3D10VertexShader **out)
{
	return shader_get((variable *)iface, index, STAGE_VERTEX, (IUnknown **)out);
}

static HRESULT WINAPI shader_geometry(ID3D10EffectShaderVariable *iface, UINT index, ID3D10GeometryShader **out)
{
	return shader_get((variable *)iface, index, STAGE_GEOMETRY, (IUnknown **)out);
}
