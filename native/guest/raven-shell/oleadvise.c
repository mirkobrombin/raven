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
