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

/* An element past the end leaves empty places before it. */
static HRESULT WINAPI collection_insert(IMFCollection *self, DWORD index, IUnknown *element)
{
	collection *list = (collection *)self;
	const DWORD count = max(list->count, index) + 1;
	if (!count || count > MAXLONG / sizeof *list->elements)
		return E_OUTOFMEMORY;
	if (count > list->room) {
		const DWORD room = max(count, list->room * 2);
		IUnknown **elements = LocalAlloc(LPTR, room * sizeof *elements);
		if (!elements)
			return E_OUTOFMEMORY;
		if (list->count)
			memcpy(elements, list->elements, list->count * sizeof *elements);
		LocalFree(list->elements);
		list->elements = elements;
		list->room = room;
	}
	if (index < list->count)
		memmove(&list->elements[index + 1], &list->elements[index], (list->count - index) * sizeof *list->elements);
	else
		memset(&list->elements[list->count], 0, (index - list->count) * sizeof *list->elements);
	if ((list->elements[index] = element))
		IUnknown_AddRef(element);
	list->count = count;
	return S_OK;
}

static HRESULT WINAPI collection_add(IMFCollection *self, IUnknown *element) { return collection_insert(self, ((collection *)self)->count, element); }

static HRESULT WINAPI collection_remove(IMFCollection *self, DWORD index, IUnknown **out)
{
	collection *list = (collection *)self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (index >= list->count)
		return E_INVALIDARG;
	*out = list->elements[index];
	--list->count;
	memmove(&list->elements[index], &list->elements[index + 1], (list->count - index) * sizeof *list->elements);
	return S_OK;
}

static IMFCollectionVtbl collection_table = {
	collection_query, collection_reference, collection_release, collection_count, collection_get, collection_add, collection_remove, collection_insert, collection_clear
};

__declspec(dllexport) HRESULT WINAPI MFCreateCollection(IMFCollection **out)
{
	collection *list;
	if (!out)
		return E_POINTER;
	if (!(list = LocalAlloc(LPTR, sizeof *list)))
		return E_OUTOFMEMORY;
	list->face.lpVtbl = &collection_table;
	list->references = 1;
	*out = &list->face;
	return S_OK;
}

/* Streams ---------------------------------------------------------------------------------------------------- */

typedef struct {
	IMFStreamDescriptor face;
	IMFAttributes *attributes;
	IMFMediaTypeHandler handler;
	LONG references;
	DWORD id;
	CRITICAL_SECTION lock;
	IMFMediaType *current;
	DWORD count;
	IMFMediaType *types[];
} stream_descriptor;

FORWARD_ATTRIBUTES(stream, IMFStreamDescriptor, stream_descriptor)

static stream_descriptor *stream_of_handler(IMFMediaTypeHandler *self) { return CONTAINING_RECORD(self, stream_descriptor, handler); }

static HRESULT WINAPI stream_query(IMFStreamDescriptor *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFAttributes) || guid_equal(iid, &IID_IMFStreamDescriptor))
		*out = self;
	else if (guid_equal(iid, &IID_IMFMediaTypeHandler))
		*out = &((stream_descriptor *)self)->handler;
	else
		return E_NOINTERFACE;
	IMFStreamDescriptor_AddRef(self);
	return S_OK;
}

static ULONG WINAPI stream_reference(IMFStreamDescriptor *self) { return (ULONG)InterlockedIncrement(&((stream_descriptor *)self)->references); }
