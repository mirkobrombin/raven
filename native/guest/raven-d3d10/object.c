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
