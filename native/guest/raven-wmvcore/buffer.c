/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The memory of a sample, with the things a program may attach to it. */
#include "wmvcore.h"

typedef struct property {
	struct property *next;
	GUID id;
	DWORD size;
	BYTE value[];
} property;

typedef struct {
	INSSBuffer3 face;
	LONG references;
	DWORD size, length;
	property *properties;
	BYTE bytes[];
} buffer;

static HRESULT WINAPI buffer_query(INSSBuffer3 *self, REFIID iid, void **out)
{
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_INSSBuffer) || same(iid, &IID_INSSBuffer2) || same(iid, &IID_INSSBuffer3) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	INSSBuffer3_AddRef(self);
	return S_OK;
}
static ULONG WINAPI buffer_reference(INSSBuffer3 *self) { return (ULONG)InterlockedIncrement(&((buffer *)self)->references); }
static ULONG WINAPI buffer_release(INSSBuffer3 *face)
{
	buffer *const self = (buffer *)face;
	const LONG left = InterlockedDecrement(&self->references);
	property *item, *next;
	if (left)
		return (ULONG)left;
	for (item = self->properties; item; item = next) {
		next = item->next;
		LocalFree(item);
	}
	LocalFree(self);
	return 0;
}
static HRESULT WINAPI buffer_length(INSSBuffer3 *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((buffer *)self)->length;
	return S_OK;
}
static HRESULT WINAPI buffer_set_length(INSSBuffer3 *self, DWORD length)
{
	if (length > ((buffer *)self)->size)
		return E_INVALIDARG;
	((buffer *)self)->length = length;
	return S_OK;
}
static HRESULT WINAPI buffer_most(INSSBuffer3 *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((buffer *)self)->size;
	return S_OK;
}
static HRESULT WINAPI buffer_bytes(INSSBuffer3 *self, BYTE **out)
{
	if (!out)
		return E_POINTER;
	*out = ((buffer *)self)->bytes;
	return S_OK;
}
static HRESULT WINAPI buffer_both(INSSBuffer3 *self, BYTE **out, DWORD *length)
{
	if (!out || !length)
		return E_POINTER;
	*length = ((buffer *)self)->length;
	return buffer_bytes(self, out);
}
static HRESULT WINAPI buffer_no_properties(INSSBuffer3 *self, DWORD size, BYTE *properties) { return E_NOTIMPL; }

static property **find_property(buffer *self, const GUID *id)
{
	property **at = &self->properties;
	while (*at && !same(&(*at)->id, id))
		at = &(*at)->next;
	return at;
}
static HRESULT WINAPI buffer_set_property(INSSBuffer3 *self, GUID id, void *value, DWORD size)
{
	property **const at = find_property((buffer *)self, &id), *const old = *at;
	property *made = NULL;
	if (value && size) {
		if (!(made = LocalAlloc(LMEM_FIXED, sizeof *made + size)))
			return E_OUTOFMEMORY;
		made->next = old ? old->next : NULL;
		made->id = id;
		made->size = size;
		memcpy(made->value, value, size);
	}
	*at = made ? made : old ? old->next : NULL;
	LocalFree(old);
	return S_OK;
}
static HRESULT WINAPI buffer_property(INSSBuffer3 *self, GUID id, void *value, DWORD *size)
{
	const property *const found = *find_property((buffer *)self, &id);
	const DWORD room = size ? *size : 0;
	if (!size)
		return E_POINTER;
	if (!found)
		return NS_E_UNSUPPORTED_PROPERTY;
	*size = found->size;
	if (!value)
		return S_OK;
	if (room < found->size)
		return NS_E_SDK_BUFFERTOOSMALL;
	memcpy(value, found->value, found->size);
	return S_OK;
}
static const INSSBuffer3Vtbl buffer_table = {buffer_query, buffer_reference, buffer_release, buffer_length, buffer_set_length, buffer_most, buffer_bytes,
	buffer_both, buffer_no_properties, buffer_no_properties, buffer_set_property, buffer_property};

HRESULT make_buffer(DWORD size, INSSBuffer **out)
{
	buffer *const self = LocalAlloc(LMEM_FIXED, sizeof *self + size);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = (INSSBuffer3Vtbl *)&buffer_table;
	self->references = 1;
	self->size = self->length = size;
	self->properties = NULL;
	*out = (INSSBuffer *)&self->face;
	return S_OK;
}
