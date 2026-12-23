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

static ULONG WINAPI stream_release(IMFStreamDescriptor *self)
{
	stream_descriptor *stream = (stream_descriptor *)self;
	const LONG left = InterlockedDecrement(&stream->references);
	if (left)
		return (ULONG)left;
	for (DWORD index = 0; index < stream->count; ++index)
		if (stream->types[index])
			IMFMediaType_Release(stream->types[index]);
	if (stream->current)
		IMFMediaType_Release(stream->current);
	if (stream->attributes)
		IMFAttributes_Release(stream->attributes);
	DeleteCriticalSection(&stream->lock);
	LocalFree(stream);
	return 0;
}

static HRESULT WINAPI stream_id(IMFStreamDescriptor *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((stream_descriptor *)self)->id;
	return S_OK;
}

static HRESULT WINAPI stream_handler(IMFStreamDescriptor *self, IMFMediaTypeHandler **out)
{
	if (!out)
		return E_POINTER;
	*out = &((stream_descriptor *)self)->handler;
	IMFStreamDescriptor_AddRef(self);
	return S_OK;
}

static IMFStreamDescriptorVtbl stream_table = {stream_query, stream_reference, stream_release, ATTRIBUTE_METHODS(stream), stream_id, stream_handler};

static HRESULT WINAPI handler_query(IMFMediaTypeHandler *self, REFIID iid, void **out)
{
	return stream_query(&stream_of_handler(self)->face, iid, out);
}

static ULONG WINAPI handler_reference(IMFMediaTypeHandler *self) { return stream_reference(&stream_of_handler(self)->face); }
static ULONG WINAPI handler_release(IMFMediaTypeHandler *self) { return stream_release(&stream_of_handler(self)->face); }

static HRESULT WINAPI handler_supported(IMFMediaTypeHandler *self, IMFMediaType *type, IMFMediaType **closest)
{
	const DWORD wanted = MF_MEDIATYPE_EQUAL_MAJOR_TYPES | MF_MEDIATYPE_EQUAL_FORMAT_TYPES;
	stream_descriptor *stream = stream_of_handler(self);
	DWORD flags;
	if (!type)
		return E_POINTER;
	if (closest)
		*closest = NULL;
	for (DWORD index = 0; index < stream->count; ++index)
		if (SUCCEEDED(IMFMediaType_IsEqual(stream->types[index], type, &flags)) && (flags & wanted) == wanted)
			return S_OK;
	return MF_E_INVALIDMEDIATYPE;
}

static HRESULT WINAPI handler_count(IMFMediaTypeHandler *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = stream_of_handler(self)->count;
	return S_OK;
}

static HRESULT WINAPI handler_get(IMFMediaTypeHandler *self, DWORD index, IMFMediaType **out)
{
	stream_descriptor *stream = stream_of_handler(self);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (index >= stream->count)
		return MF_E_NO_MORE_TYPES;
	*out = stream->types[index];
	IMFMediaType_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI handler_set_current(IMFMediaTypeHandler *self, IMFMediaType *type)
{
	stream_descriptor *stream = stream_of_handler(self);
	IMFMediaType *before;
	if (!type)
		return E_POINTER;
	IMFMediaType_AddRef(type);
	EnterCriticalSection(&stream->lock);
	before = stream->current;
	stream->current = type;
	LeaveCriticalSection(&stream->lock);
	if (before)
		IMFMediaType_Release(before);
	return S_OK;
}

static HRESULT WINAPI handler_current(IMFMediaTypeHandler *self, IMFMediaType **out)
{
	stream_descriptor *stream = stream_of_handler(self);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&stream->lock);
	if ((*out = stream->current))
		IMFMediaType_AddRef(*out);
	LeaveCriticalSection(&stream->lock);
	return *out ? S_OK : MF_E_NOT_INITIALIZED;
}

/* The major type of the current type, or of the first the stream has. */
static HRESULT WINAPI handler_major(IMFMediaTypeHandler *self, GUID *out)
{
	IMFMediaType *type;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (FAILED(handler_current(self, &type)) && FAILED(handler_get(self, 0, &type)))
		return MF_E_ATTRIBUTENOTFOUND;
	status = IMFMediaType_GetGUID(type, &MF_MT_MAJOR_TYPE, out);
	IMFMediaType_Release(type);
	return status;
}

static IMFMediaTypeHandlerVtbl handler_table = {
	handler_query, handler_reference, handler_release, handler_supported, handler_count, handler_get, handler_set_current, handler_current, handler_major
};

__declspec(dllexport) HRESULT WINAPI MFCreateStreamDescriptor(DWORD id, DWORD count, IMFMediaType **types, IMFStreamDescriptor **out)
{
	stream_descriptor *stream;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!count || !types || count > MAXLONG / sizeof *types)
		return E_INVALIDARG;
	if (!(stream = LocalAlloc(LPTR, offsetof(stream_descriptor, types) + count * sizeof *types)))
		return E_OUTOFMEMORY;
	stream->face.lpVtbl = &stream_table;
	stream->handler.lpVtbl = &handler_table;
	stream->references = 1;
	stream->id = id;
	InitializeCriticalSection(&stream->lock);
	status = MFCreateAttributes(&stream->attributes, 0);
	for (DWORD index = 0; SUCCEEDED(status) && index < count; ++index) {
		if (!types[index])
			status = E_INVALIDARG;
		else {
			stream->types[index] = types[index];
			IMFMediaType_AddRef(types[index]);
			stream->count = index + 1;
		}
	}
	if (FAILED(status)) {
		stream_release(&stream->face);
		return status;
	}
	*out = &stream->face;
	return S_OK;
}

/* Presentations ---------------------------------------------------------------------------------------------- */

typedef struct {
	IMFStreamDescriptor *stream;
	BOOL selected;
} presented_stream;

typedef struct {
	IMFPresentationDescriptor face;
	IMFAttributes *attributes;
	LONG references;
	DWORD count;
	presented_stream streams[];
} presentation_descriptor;

FORWARD_ATTRIBUTES(presentation, IMFPresentationDescriptor, presentation_descriptor)

static HRESULT WINAPI presentation_query(IMFPresentationDescriptor *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid_equal(iid, &IID_IUnknown) && !guid_equal(iid, &IID_IMFAttributes) && !guid_equal(iid, &IID_IMFPresentationDescriptor))
		return E_NOINTERFACE;
	*out = self;
	IMFPresentationDescriptor_AddRef(self);
	return S_OK;
}

static ULONG WINAPI presentation_reference(IMFPresentationDescriptor *self) { return (ULONG)InterlockedIncrement(&((presentation_descriptor *)self)->references); }

static ULONG WINAPI presentation_release(IMFPresentationDescriptor *self)
{
	presentation_descriptor *presentation = (presentation_descriptor *)self;
	const LONG left = InterlockedDecrement(&presentation->references);
	if (left)
		return (ULONG)left;
	for (DWORD index = 0; index < presentation->count; ++index)
		IMFStreamDescriptor_Release(presentation->streams[index].stream);
	if (presentation->attributes)
		IMFAttributes_Release(presentation->attributes);
	LocalFree(presentation);
	return 0;
}

static HRESULT WINAPI presentation_count(IMFPresentationDescriptor *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = ((presentation_descriptor *)self)->count;
	return S_OK;
}

static HRESULT WINAPI presentation_get(IMFPresentationDescriptor *self, DWORD index, WINBOOL *selected, IMFStreamDescriptor **out)
{
	presentation_descriptor *presentation = (presentation_descriptor *)self;
	if (!selected || !out)
		return E_POINTER;
	if (index >= presentation->count)
		return E_INVALIDARG;
	*selected = presentation->streams[index].selected;
	*out = presentation->streams[index].stream;
	IMFStreamDescriptor_AddRef(*out);
	return S_OK;
}

static HRESULT choose_stream(IMFPresentationDescriptor *self, DWORD index, BOOL selected)
{
	presentation_descriptor *presentation = (presentation_descriptor *)self;
	if (index >= presentation->count)
		return E_INVALIDARG;
	InterlockedExchange((volatile LONG *)&presentation->streams[index].selected, selected);
	return S_OK;
}

static HRESULT WINAPI presentation_select(IMFPresentationDescriptor *self, DWORD index) { return choose_stream(self, index, TRUE); }
static HRESULT WINAPI presentation_deselect(IMFPresentationDescriptor *self, DWORD index) { return choose_stream(self, index, FALSE); }
static HRESULT WINAPI presentation_clone(IMFPresentationDescriptor *self, IMFPresentationDescriptor **out);

static IMFPresentationDescriptorVtbl presentation_table = {
	presentation_query, presentation_reference, presentation_release, ATTRIBUTE_METHODS(presentation),
	presentation_count, presentation_get, presentation_select, presentation_deselect, presentation_clone
};

static HRESULT make_presentation(DWORD count, presentation_descriptor **out)
{
	presentation_descriptor *presentation;
	HRESULT status;
	if (count > MAXLONG / sizeof(presented_stream))
		return E_INVALIDARG;
	if (!(presentation = LocalAlloc(LPTR, offsetof(presentation_descriptor, streams) + count * sizeof(presented_stream))))
		return E_OUTOFMEMORY;
	presentation->face.lpVtbl = &presentation_table;
	presentation->references = 1;
	status = MFCreateAttributes(&presentation->attributes, 0);
	if (FAILED(status))
		LocalFree(presentation);
	else
		*out = presentation;
	return status;
}

static void add_stream(presentation_descriptor *presentation, IMFStreamDescriptor *stream, BOOL selected)
{
	IMFStreamDescriptor_AddRef(stream);
	presentation->streams[presentation->count].stream = stream;
	presentation->streams[presentation->count++].selected = selected;
}

/* The clone has its own attributes and selection; the streams are the same objects. */
static HRESULT WINAPI presentation_clone(IMFPresentationDescriptor *self, IMFPresentationDescriptor **out)
{
	presentation_descriptor *presentation = (presentation_descriptor *)self, *clone;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	status = make_presentation(presentation->count, &clone);
	if (FAILED(status))
		return status;
	for (DWORD index = 0; index < presentation->count; ++index)
		add_stream(clone, presentation->streams[index].stream, presentation->streams[index].selected);
	status = IMFAttributes_CopyAllItems(presentation->attributes, clone->attributes);
	if (FAILED(status))
		presentation_release(&clone->face);
	else
		*out = &clone->face;
	return status;
}

__declspec(dllexport) HRESULT WINAPI MFCreatePresentationDescriptor(DWORD count, IMFStreamDescriptor **streams, IMFPresentationDescriptor **out)
{
	presentation_descriptor *presentation;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (count && !streams)
		return E_INVALIDARG;
	for (DWORD index = 0; index < count; ++index)
		if (!streams[index])
			return E_INVALIDARG;
	status = make_presentation(count, &presentation);
	if (FAILED(status))
		return status;
	for (DWORD index = 0; index < count; ++index)
		add_stream(presentation, streams[index], FALSE);
	*out = &presentation->face;
	return S_OK;
}
