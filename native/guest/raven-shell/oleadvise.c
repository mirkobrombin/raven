/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the holders an object keeps its listeners in, for changes of its data and for what happens to its document. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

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

/* --- Listeners for data. --- */

typedef struct {
	IDataAdviseHolder iface;
	LONG refs;
	listener_list list;
} data_holder;
