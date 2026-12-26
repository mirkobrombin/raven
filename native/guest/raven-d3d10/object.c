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

static HRESULT WINAPI shader_pixel(ID3D10EffectShaderVariable *iface, UINT index, ID3D10PixelShader **out)
{
	return shader_get((variable *)iface, index, STAGE_PIXEL, (IUnknown **)out);
}

const ID3D10EffectShaderVariableVtbl shader_methods = {VARIABLE_METHODS,
	.GetShaderDesc = shader_desc, .GetVertexShader = shader_vertex, .GetGeometryShader = shader_geometry, .GetPixelShader = shader_pixel,
	.GetInputSignatureElementDesc = shader_input, .GetOutputSignatureElementDesc = shader_output};

/* ---- what shaders read ---- */

static HRESULT read_bindings(effect *of, shader *self)
{
	/* What each thing a shader reads is told by: its name, its kind and its slots, among others. */
	enum { NAME, KIND, SLOT = 5, SLOTS, FIELDS = 8 };
	UINT size, header[4];
	const BYTE *const part = find_part(self->code, self->size, "RDEF", &size);
	if (!part || size < sizeof header)
		return S_OK;
	memcpy(header, part, sizeof header);
	const UINT count = header[2], first = header[3];
	if (first > size || count > (size - first) / (FIELDS * 4))
		return E_FAIL;
	self->bindings = keep(of, count * sizeof *self->bindings);
	if (count && !self->bindings)
		return E_OUTOFMEMORY;
	for (UINT index = 0; index < count; ++index) {
		UINT fields[FIELDS];
		memcpy(fields, part + first + index * sizeof fields, sizeof fields);
		const char *const name = text_in(part, size, fields[NAME]);
		if (!name)
			return E_FAIL;
		binding *const own = &self->bindings[self->binding_count];
		const BOOL buffer = fields[KIND] == D3D10_SIT_CBUFFER || fields[KIND] == D3D10_SIT_TBUFFER;
		own->variable = effect_variable(of, name, buffer, &own->element);
		if (!own->variable)
			continue;
		own->kind = fields[KIND];
		own->slot = fields[SLOT];
		own->count = MAX(fields[SLOTS], 1);
		++self->binding_count;
	}
	return S_OK;
}

/* "2:SV_Position.xyzw; TEXCOORD0.xy": semantics with their channels, each perhaps with the buffer it goes to before it, and $SKIP for a gap. */
static UINT read_outputs(char *text, D3D10_SO_DECLARATION_ENTRY *out, UINT room)
{
	UINT count = 0;
	for (char *at = text; *at;) {
		while (*at == ' ' || *at == ';' || *at == '\t' || *at == '\n' || *at == '\r')
			*at++ = 0;
		if (!*at)
			break;
		if (count == room)
			return 0;
		D3D10_SO_DECLARATION_ENTRY *const entry = &out[count++];
		memset(entry, 0, sizeof *entry);
		if (*at >= '0' && *at <= '9') {
			UINT slot = 0;
			while (*at >= '0' && *at <= '9')
				slot = slot * 10 + (UINT)(*at++ - '0');
			entry->OutputSlot = (BYTE)slot;
			while (*at == ' ' || *at == ':')
				++at;
		}
		entry->SemanticName = at;
		entry->ComponentCount = 4;
		char *digits = NULL;
		for (; *at && *at != ';' && *at != '.' && *at != ' '; ++at)
			digits = *at >= '0' && *at <= '9' ? digits ? digits : at : NULL;
		char *const last = at;
		while (*at == ' ')
			++at;
		if (*at == '.') {
			static const char channels[] = "xyzwrgba";
			const char *found = strchr(channels, *++at);
			entry->StartComponent = found && *found ? (BYTE)((found - channels) % 4) : 0;
			entry->ComponentCount = 0;
			for (; *at && *at != ';' && *at != ' '; ++at)
				++entry->ComponentCount;
		}
		if (digits && digits != entry->SemanticName) {
			for (const char *digit = digits; digit < last; ++digit)
				entry->SemanticIndex = entry->SemanticIndex * 10 + (UINT)(*digit - '0');
			*digits = 0;
		}
		while (*at && *at != ';')
			++at;
		*last = 0;
		if (same_word(entry->SemanticName, "$SKIP"))
			entry->SemanticName = NULL;
	}
	return count;
}

static HRESULT make_streaming(ID3D10Device *device, shader *self)
{
	D3D10_SO_DECLARATION_ENTRY entries[D3D10_SO_SINGLE_BUFFER_COMPONENT_LIMIT];
	const size_t length = strlen(self->outputs) + 1;
	char *const text = ALLOC(length + 1);
	UINT stride = 0;
	if (!text)
		return E_OUTOFMEMORY;
	memcpy(text, self->outputs, length);
	const UINT count = read_outputs(text, entries, COUNT(entries));
	for (UINT index = 0; index < count; ++index)
		stride += entries[index].OutputSlot ? 0 : entries[index].ComponentCount * 4;
	for (UINT index = 0; index < count; ++index)
		if (entries[index].OutputSlot)
			stride = 0;
	const HRESULT result = CALL(device, CreateGeometryShaderWithStreamOutput, self->code, self->size, entries, count, stride, (ID3D10GeometryShader **)&self->object);
	FREE(text);
	return result;
}

HRESULT shader_make(effect *of, shader *self)
{
	HRESULT result;
	if (!self->code)
		return S_OK;
	if (self->stage == STAGE_VERTEX)
		result = CALL(of->device, CreateVertexShader, self->code, self->size, (ID3D10VertexShader **)&self->object);
	else if (self->stage == STAGE_PIXEL)
		result = CALL(of->device, CreatePixelShader, self->code, self->size, (ID3D10PixelShader **)&self->object);
	else if (self->outputs)
		result = make_streaming(of->device, self);
	else
		result = CALL(of->device, CreateGeometryShader, self->code, self->size, (ID3D10GeometryShader **)&self->object);
	if (SUCCEEDED(result))
		D3DGetInputSignatureBlob(self->code, self->size, &self->signature);
	return SUCCEEDED(result) ? read_bindings(of, self) : result;
}
