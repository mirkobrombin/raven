/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the holders an object keeps its listeners in, for changes of its data and for what happens to its document. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"

/* The listeners of a holder. A connection keeps its number for as long as it lasts. */
typedef struct {
	STATDATA *items;
	ULONG count, capacity;
	DWORD last;
} listener_list;

static BOOL copy_format(FORMATETC *to, const FORMATETC *from)
{
	*to = *from;
	if (!from->ptd)
		return TRUE;
	to->ptd = CoTaskMemAlloc(from->ptd->tdSize);
	if (to->ptd)
		CopyMemory(to->ptd, from->ptd, from->ptd->tdSize);
	return to->ptd != NULL;
}

static void release_listener(STATDATA *item)
{
	CoTaskMemFree(item->formatetc.ptd);
	if (item->pAdvSink)
		IAdviseSink_Release(item->pAdvSink);
}

static HRESULT add_listener(listener_list *list, const FORMATETC *format, DWORD flags, IAdviseSink *sink, DWORD *connection)
{
	static const FORMATETC none;
	if (list->count == list->capacity) {
		const ULONG capacity = list->capacity ? list->capacity * 2 : 4;
		STATDATA *items = CoTaskMemRealloc(list->items, capacity * sizeof *items);
		if (!items)
			return E_OUTOFMEMORY;
		list->items = items;
		list->capacity = capacity;
	}
	STATDATA *item = &list->items[list->count];
	if (!copy_format(&item->formatetc, format ? format : &none))
		return E_OUTOFMEMORY;
	item->advf = flags;
	item->pAdvSink = sink;
	if (sink)
		IAdviseSink_AddRef(sink);
	item->dwConnection = *connection = ++list->last;
	++list->count;
	return S_OK;
}

static HRESULT remove_listener(listener_list *list, DWORD connection)
{
	ULONG index;
	for (index = 0; index < list->count; ++index) {
		if (list->items[index].dwConnection != connection)
			continue;
		STATDATA gone = list->items[index];
		--list->count;
		MoveMemory(&list->items[index], &list->items[index + 1], (list->count - index) * sizeof gone);
		release_listener(&gone);
		return S_OK;
	}
	return OLE_E_NOCONNECTION;
}

static void drop_listeners(listener_list *list)
{
	while (list->count)
		release_listener(&list->items[--list->count]);
	CoTaskMemFree(list->items);
}

/* --- The enumerator: a copy of the listeners at the time it was asked for. --- */

typedef struct {
	IEnumSTATDATA iface;
	LONG refs;
	listener_list list;
	ULONG next;
} listener_enumerator;

static HRESULT enumerate(const listener_list *list, ULONG next, IEnumSTATDATA **out);

static HRESULT WINAPI enum_QueryInterface(IEnumSTATDATA *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IEnumSTATDATA) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumSTATDATA_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI enum_AddRef(IEnumSTATDATA *iface)
{
	return InterlockedIncrement(&((listener_enumerator *)iface)->refs);
}

static ULONG WINAPI enum_Release(IEnumSTATDATA *iface)
{
	listener_enumerator *self = (listener_enumerator *)iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		drop_listeners(&self->list);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return refs;
}

static HRESULT WINAPI enum_Next(IEnumSTATDATA *iface, ULONG wanted, STATDATA *out, ULONG *fetched)
{
	listener_enumerator *self = (listener_enumerator *)iface;
	ULONG given = 0;
	if (!out || (wanted > 1 && !fetched))
		return E_INVALIDARG;
	for (; given < wanted && self->next < self->list.count; ++given, ++self->next) {
		const STATDATA *item = &self->list.items[self->next];
		out[given] = *item;
		if (!copy_format(&out[given].formatetc, &item->formatetc))
			break;
		if (item->pAdvSink)
			IAdviseSink_AddRef(item->pAdvSink);
	}
	if (fetched)
		*fetched = given;
	return given == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI enum_Skip(IEnumSTATDATA *iface, ULONG count)
{
	listener_enumerator *self = (listener_enumerator *)iface;
	const ULONG left = self->list.count - self->next;
	self->next += count < left ? count : left;
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI enum_Reset(IEnumSTATDATA *iface)
{
	((listener_enumerator *)iface)->next = 0;
	return S_OK;
}

static HRESULT WINAPI enum_Clone(IEnumSTATDATA *iface, IEnumSTATDATA **out)
{
	listener_enumerator *self = (listener_enumerator *)iface;
	return out ? enumerate(&self->list, self->next, out) : E_POINTER;
}

static const IEnumSTATDATAVtbl enum_vtbl = {enum_QueryInterface, enum_AddRef, enum_Release, enum_Next, enum_Skip, enum_Reset, enum_Clone};

static HRESULT enumerate(const listener_list *list, ULONG next, IEnumSTATDATA **out)
{
	ULONG index;
	DWORD connection;
	listener_enumerator *made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	made->iface.lpVtbl = (IEnumSTATDATAVtbl *)&enum_vtbl;
	made->refs = 1;
	made->next = next;
	for (index = 0; index < list->count; ++index) {
		const STATDATA *item = &list->items[index];
		if (FAILED(add_listener(&made->list, &item->formatetc, item->advf, item->pAdvSink, &connection))) {
			IEnumSTATDATA_Release(&made->iface);
			return E_OUTOFMEMORY;
		}
		made->list.items[index].dwConnection = item->dwConnection;
	}
	*out = &made->iface;
	return S_OK;
}

HRESULT raven_enum_connections(STATDATA *rows, ULONG count, IEnumSTATDATA **out)
{
	const listener_list list = {rows, count, count, 0};
	return enumerate(&list, 0, out);
}

/* --- Listeners for data. --- */

typedef struct {
	IDataAdviseHolder iface;
	LONG refs;
	listener_list list;
} data_holder;

static HRESULT WINAPI data_QueryInterface(IDataAdviseHolder *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDataAdviseHolder) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IDataAdviseHolder_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI data_AddRef(IDataAdviseHolder *iface)
{
	return InterlockedIncrement(&((data_holder *)iface)->refs);
}

static ULONG WINAPI data_Release(IDataAdviseHolder *iface)
{
	data_holder *self = (data_holder *)iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		drop_listeners(&self->list);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return refs;
}

/* Tells one listener, with the data in the format it asked for unless it only wants to know. */
static void tell(IDataObject *object, const STATDATA *item, BOOL with_data)
{
	FORMATETC format = item->formatetc;
	STGMEDIUM medium;
	ZeroMemory(&medium, sizeof medium);
	if (with_data && FAILED(IDataObject_GetData(object, &format, &medium)))
		ZeroMemory(&medium, sizeof medium);
	IAdviseSink_OnDataChange(item->pAdvSink, &format, &medium);
	if (medium.tymed != TYMED_NULL)
		ReleaseStgMedium(&medium);
}

/* A listener that asks to be primed hears at once; one that also wants to hear only once is not kept. */
static HRESULT WINAPI data_Advise(IDataAdviseHolder *iface, IDataObject *object, FORMATETC *format, DWORD flags, IAdviseSink *sink, DWORD *connection)
{
	data_holder *self = (data_holder *)iface;
	if (!connection || !sink || !format)
		return E_INVALIDARG;
	*connection = 0;
	if (flags & ADVF_PRIMEFIRST && object) {
		const STATDATA item = {*format, flags, sink, 0};
		tell(object, &item, !(flags & ADVF_NODATA));
		if (flags & ADVF_ONLYONCE)
			return S_OK;
	}
	return add_listener(&self->list, format, flags, sink, connection);
}

static HRESULT WINAPI data_Unadvise(IDataAdviseHolder *iface, DWORD connection)
{
	return remove_listener(&((data_holder *)iface)->list, connection);
}

static HRESULT WINAPI data_EnumAdvise(IDataAdviseHolder *iface, IEnumSTATDATA **out)
{
	return out ? enumerate(&((data_holder *)iface)->list, 0, out) : E_POINTER;
}

/* An object that stops sends its data once more, to the listeners that asked for that; those it told before without the data get it now. */
static HRESULT WINAPI data_SendOnDataChange(IDataAdviseHolder *iface, IDataObject *object, DWORD reserved, DWORD flags)
{
	data_holder *self = (data_holder *)iface;
	const BOOL stopping = (flags & ADVF_DATAONSTOP) != 0;
	IEnumSTATDATA *listeners;
	STATDATA item;
	if (!object)
		return E_INVALIDARG;
	/* A listener may leave, or let go of the holder, as it hears. */
	HRESULT result = enumerate(&self->list, 0, &listeners);
	if (FAILED(result))
		return result;
	IDataAdviseHolder_AddRef(iface);
	while (IEnumSTATDATA_Next(listeners, 1, &item, NULL) == S_OK) {
		if (!stopping || item.advf & ADVF_DATAONSTOP)
			tell(object, &item, stopping || !((item.advf | flags) & ADVF_NODATA));
		if (item.advf & ADVF_ONLYONCE && !stopping)
			remove_listener(&self->list, item.dwConnection);
		release_listener(&item);
	}
	IEnumSTATDATA_Release(listeners);
	IDataAdviseHolder_Release(iface);
	return S_OK;
}

static const IDataAdviseHolderVtbl data_vtbl = {data_QueryInterface, data_AddRef, data_Release, data_Advise, data_Unadvise, data_EnumAdvise,
	data_SendOnDataChange};

HRESULT WINAPI CreateDataAdviseHolder(LPDATAADVISEHOLDER *out)
{
	if (!out)
		return E_POINTER;
	data_holder *holder = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *holder);
	*out = holder ? &holder->iface : NULL;
	if (!holder)
		return E_OUTOFMEMORY;
	holder->iface.lpVtbl = (IDataAdviseHolderVtbl *)&data_vtbl;
	holder->refs = 1;
	return S_OK;
}

/* --- Listeners for the document. --- */

typedef struct {
	IOleAdviseHolder iface;
	LONG refs;
	listener_list list;
} document_holder;

static HRESULT WINAPI document_QueryInterface(IOleAdviseHolder *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IOleAdviseHolder) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IOleAdviseHolder_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI document_AddRef(IOleAdviseHolder *iface)
{
	return InterlockedIncrement(&((document_holder *)iface)->refs);
}

static ULONG WINAPI document_Release(IOleAdviseHolder *iface)
{
	document_holder *self = (document_holder *)iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		drop_listeners(&self->list);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return refs;
}

static HRESULT WINAPI document_Advise(IOleAdviseHolder *iface, IAdviseSink *sink, DWORD *connection)
{
	if (!sink || !connection)
		return E_INVALIDARG;
	*connection = 0;
	return add_listener(&((document_holder *)iface)->list, NULL, 0, sink, connection);
}

static HRESULT WINAPI document_Unadvise(IOleAdviseHolder *iface, DWORD connection)
{
	return remove_listener(&((document_holder *)iface)->list, connection);
}

static HRESULT WINAPI document_EnumAdvise(IOleAdviseHolder *iface, IEnumSTATDATA **out)
{
	return out ? enumerate(&((document_holder *)iface)->list, 0, out) : E_POINTER;
}

enum document_event { RENAMED, SAVED, CLOSED };

static HRESULT tell_all(IOleAdviseHolder *iface, enum document_event event, IMoniker *name)
{
	IEnumSTATDATA *listeners;
	STATDATA item;
	const HRESULT result = enumerate(&((document_holder *)iface)->list, 0, &listeners);
	if (FAILED(result))
		return result;
	IOleAdviseHolder_AddRef(iface);
	while (IEnumSTATDATA_Next(listeners, 1, &item, NULL) == S_OK) {
		if (event == RENAMED)
			IAdviseSink_OnRename(item.pAdvSink, name);
		else if (event == SAVED)
			IAdviseSink_OnSave(item.pAdvSink);
		else
			IAdviseSink_OnClose(item.pAdvSink);
		release_listener(&item);
	}
	IEnumSTATDATA_Release(listeners);
	IOleAdviseHolder_Release(iface);
	return S_OK;
}

static HRESULT WINAPI document_SendOnRename(IOleAdviseHolder *iface, IMoniker *name)
{
	return tell_all(iface, RENAMED, name);
}

static HRESULT WINAPI document_SendOnSave(IOleAdviseHolder *iface)
{
	return tell_all(iface, SAVED, NULL);
}

static HRESULT WINAPI document_SendOnClose(IOleAdviseHolder *iface)
{
	return tell_all(iface, CLOSED, NULL);
}

static const IOleAdviseHolderVtbl document_vtbl = {document_QueryInterface, document_AddRef, document_Release, document_Advise, document_Unadvise,
	document_EnumAdvise, document_SendOnRename, document_SendOnSave, document_SendOnClose};

HRESULT WINAPI CreateOleAdviseHolder(LPOLEADVISEHOLDER *out)
{
	if (!out)
		return E_POINTER;
	document_holder *holder = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *holder);
	*out = holder ? &holder->iface : NULL;
	if (!holder)
		return E_OUTOFMEMORY;
	holder->iface.lpVtbl = (IOleAdviseHolderVtbl *)&document_vtbl;
	holder->refs = 1;
	return S_OK;
}
