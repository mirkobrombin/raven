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
