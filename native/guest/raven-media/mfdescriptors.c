/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: collections, and the descriptors of a stream and of the streams of a presentation. */
#include "mfplat.h"

/* Collections ------------------------------------------------------------------------------------------------ */

typedef struct {
	IMFCollection face;
	LONG references;
	IUnknown **elements;
	DWORD count, room;
} collection;

static HRESULT WINAPI collection_query(IMFCollection *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid_equal(iid, &IID_IUnknown) && !guid_equal(iid, &IID_IMFCollection))
		return E_NOINTERFACE;
	*out = self;
	IMFCollection_AddRef(self);
	return S_OK;
}

static ULONG WINAPI collection_reference(IMFCollection *self) { return (ULONG)InterlockedIncrement(&((collection *)self)->references); }

static HRESULT WINAPI collection_clear(IMFCollection *self)
{
	collection *list = (collection *)self;
	while (list->count) {
		IUnknown *element = list->elements[--list->count];
		if (element)
			IUnknown_Release(element);
	}
	return S_OK;
}

static ULONG WINAPI collection_release(IMFCollection *self)
{
	collection *list = (collection *)self;
	const LONG left = InterlockedDecrement(&list->references);
	if (left)
		return (ULONG)left;
	collection_clear(self);
	LocalFree(list->elements);
	LocalFree(list);
	return 0;
}

static HRESULT WINAPI collection_count(IMFCollection *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((collection *)self)->count;
	return S_OK;
}

static HRESULT WINAPI collection_get(IMFCollection *self, DWORD index, IUnknown **out)
{
	collection *list = (collection *)self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (index >= list->count)
		return E_INVALIDARG;
	if (!(*out = list->elements[index]))
		return E_UNEXPECTED;
	IUnknown_AddRef(*out);
	return S_OK;
}
