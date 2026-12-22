/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the data cache: the pictures of an object that show it while its program does not run. They follow the object
 * when it does, and are kept in the storage of the object. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"
#include "oleobject.h"

/* A format that is kept, and its data once there is any. An entry for "the view" takes the first picture the object can give. */
typedef struct entry {
	struct entry *next;
	DWORD id, flags, connection;
	FORMATETC format;
	STGMEDIUM medium;
	BOOL view;
} entry;

typedef struct {
	IUnknown inner;
	IUnknown *outer;
	LONG refs;
	IDataObject data;
	IPersistStorage persist;
	IViewObject2 view;
	IOleCache2 cache;
	IOleCacheControl control;
	IAdviseSink sink; /* does not keep the cache alive: the object it listens to is let go of before the cache ends */
	CLSID clsid;
	IStorage *storage;
	entry *entries;
	DWORD last, view_aspect, view_flags;
	BOOL dirty;
	IDataObject *running; /* the object that runs, which owns this cache or is let go of by its owner */
	IAdviseSink *viewer;
} data_cache;

#define SELF(iface, member) CONTAINING_RECORD(iface, data_cache, member)

/* What the interfaces share: they all belong to the outer object. */
#define OUTER_CALLS(prefix, type, member) \
	static HRESULT WINAPI prefix##_QueryInterface(type *iface, REFIID iid, void **out) \
	{ \
		return IUnknown_QueryInterface(SELF(iface, member)->outer, iid, out); \
	} \
	static ULONG WINAPI prefix##_AddRef(type *iface) \
	{ \
		return IUnknown_AddRef(SELF(iface, member)->outer); \
	} \
	static ULONG WINAPI prefix##_Release(type *iface) \
	{ \
		return IUnknown_Release(SELF(iface, member)->outer); \
	}

OUTER_CALLS(data, IDataObject, data)
OUTER_CALLS(persist, IPersistStorage, persist)
OUTER_CALLS(view, IViewObject2, view)
OUTER_CALLS(cache, IOleCache2, cache)
OUTER_CALLS(control, IOleCacheControl, control)

/* --- Entries. --- */

static void clear_medium(entry *item)
{
	if (item->medium.tymed != TYMED_NULL)
		ReleaseStgMedium(&item->medium);
	ZeroMemory(&item->medium, sizeof item->medium);
}

static void drop_entry(data_cache *self, entry *item)
{
	entry **at = &self->entries;
	while (*at != item)
		at = &(*at)->next;
	*at = item->next;
	if (item->connection && self->running)
		IDataObject_DUnadvise(self->running, item->connection);
	clear_medium(item);
	HeapFree(GetProcessHeap(), 0, item);
}
