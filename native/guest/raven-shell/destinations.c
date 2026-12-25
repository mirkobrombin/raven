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

static HRESULT STDMETHODCALLTYPE walk_next(IEnumObjects *face, ULONG wanted, REFIID iid, void **out, ULONG *fetched)
{
	Collection *const self = COLLECTION(face);
	ULONG given = 0;
	HRESULT status = S_OK;
	if (!out || (wanted > 1 && !fetched))
		return E_INVALIDARG;
	while (given < wanted && self->at < self->count && SUCCEEDED(status = IUnknown_QueryInterface(self->items[self->at], iid, out + given))) {
		++self->at;
		++given;
	}
	if (fetched)
		*fetched = given;
	return FAILED(status) ? status : given == wanted ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE walk_skip(IEnumObjects *face, ULONG count)
{
	Collection *const self = COLLECTION(face);
	const ULONG left = self->count > self->at ? self->count - self->at : 0;
	self->at += min(count, left);
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE walk_reset(IEnumObjects *face)
{
	COLLECTION(face)->at = 0;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE walk_clone(IEnumObjects *face, IEnumObjects **out)
{
	Collection *const self = COLLECTION(face);
	IObjectCollection *copy;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = raven_make_collection(&IID_IObjectCollection, (void **)&copy)))
		return status;
	status = collection_add_all(copy, (IObjectArray *)&self->collection);
	COLLECTION(copy)->at = self->at;
	if (SUCCEEDED(status))
		status = IObjectCollection_QueryInterface(copy, &IID_IEnumObjects, (void **)out);
	IObjectCollection_Release(copy);
	return status;
}

static const IObjectCollectionVtbl collection_methods = {UNKNOWN_METHODS, collection_count, collection_at, collection_add, collection_add_all,
	collection_remove, collection_clear};
static const IEnumObjectsVtbl walk_methods = {UNKNOWN_METHODS, walk_next, walk_skip, walk_reset, walk_clone};
static const FaceEntry collection_faces[] = {FACE(Collection, collection, IID_IObjectCollection, collection_methods),
	FACE(Collection, collection, IID_IObjectArray, collection_methods), FACE(Collection, walk, IID_IEnumObjects, walk_methods), NO_FACE};

static void collection_end(Object *object)
{
	Collection *const self = (Collection *)object;
	collection_clear((IObjectCollection *)&self->collection);
	HeapFree(GetProcessHeap(), 0, self->items);
}

HRESULT raven_make_collection(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Collection), collection_faces, collection_end), iid, out);
}

/* ---- the lists of a program ---- */

typedef struct {
	Object object;
	Face face;
	BOOL begun;
} List;

static HRESULT STDMETHODCALLTYPE list_application(ICustomDestinationList *face, LPCWSTR name) { return name && *name ? S_OK : E_INVALIDARG; }

/* Nothing was ever removed by the user from a list that is not shown. */
static HRESULT STDMETHODCALLTYPE list_begin(ICustomDestinationList *face, UINT *slots, REFIID iid, void **removed)
{
	if (!slots || !removed)
		return E_POINTER;
	*slots = 10;
	OBJECT_OF(List, face)->begun = TRUE;
	return raven_make_collection(iid, removed);
}

static HRESULT list_change(ICustomDestinationList *face)
{
	return OBJECT_OF(List, face)->begun ? S_OK : E_UNEXPECTED;
}

static HRESULT STDMETHODCALLTYPE list_category(ICustomDestinationList *face, LPCWSTR name, IObjectArray *items)
{
	return name && items ? list_change(face) : E_INVALIDARG;
}
