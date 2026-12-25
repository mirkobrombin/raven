/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: collections of objects, and the lists of recent and frequent documents a program keeps under its button of the
 * taskbar. The desktop's own taskbar shows no such lists, so what a program puts there is taken and lasts as long as its object. */
#include "object.h"
#include "ownclasses.h"

/* ---- a collection ---- */

typedef struct {
	Object object;
	Face collection, walk;
	IUnknown **items;
	UINT count, room, at;
} Collection;

#define COLLECTION(face) OBJECT_OF(Collection, face)

static HRESULT STDMETHODCALLTYPE collection_count(IObjectCollection *face, UINT *count)
{
	if (!count)
		return E_POINTER;
	*count = COLLECTION(face)->count;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE collection_at(IObjectCollection *face, UINT index, REFIID iid, void **out)
{
	const Collection *const self = COLLECTION(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return index < self->count ? IUnknown_QueryInterface(self->items[index], iid, out) : E_BOUNDS;
}

static HRESULT STDMETHODCALLTYPE collection_add(IObjectCollection *face, IUnknown *item)
{
	Collection *const self = COLLECTION(face);
	if (!item)
		return E_INVALIDARG;
	if (self->count == self->room) {
		const UINT room = self->room ? self->room * 2 : 8;
		IUnknown **const grown = self->items ? HeapReAlloc(GetProcessHeap(), 0, self->items, room * sizeof *grown)
			: HeapAlloc(GetProcessHeap(), 0, room * sizeof *grown);
		if (!grown)
			return E_OUTOFMEMORY;
		self->items = grown;
		self->room = room;
	}
	IUnknown_AddRef(item);
	self->items[self->count++] = item;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE collection_add_all(IObjectCollection *face, IObjectArray *source)
{
	UINT count = 0;
	HRESULT status = source ? IObjectArray_GetCount(source, &count) : E_INVALIDARG;
	for (UINT at = 0; SUCCEEDED(status) && at < count; ++at) {
		IUnknown *item;
		if (SUCCEEDED(status = IObjectArray_GetAt(source, at, &IID_IUnknown, (void **)&item))) {
			status = collection_add(face, item);
			IUnknown_Release(item);
		}
	}
	return status;
}

static HRESULT STDMETHODCALLTYPE collection_remove(IObjectCollection *face, UINT index)
{
	Collection *const self = COLLECTION(face);
	if (index >= self->count)
		return E_BOUNDS;
	IUnknown *const removed = self->items[index];
	memmove(self->items + index, self->items + index + 1, (--self->count - index) * sizeof *self->items);
	IUnknown_Release(removed);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE collection_clear(IObjectCollection *face)
{
	Collection *const self = COLLECTION(face);
	while (self->count) {
		IUnknown *const last = self->items[--self->count];
		IUnknown_Release(last);
	}
	self->at = 0;
	return S_OK;
}
