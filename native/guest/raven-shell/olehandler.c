/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the object a document holds in place of one served by another program. It answers from the pictures kept with
 * the document, and from the registry, until the object has to run; then it starts the program and passes the calls on. A link is the
 * same object, which runs what its source names. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"
#include "moniker.h"
#include "oleobject.h"

typedef struct {
	IUnknown inner;
	IUnknown *outer;
	LONG refs;
	IOleObject object;
	IRunnableObject runnable;
	IDataObject data;
	IPersistStorage persist;
	IOleLink link;
	IAdviseSink sink; /* does not keep the handler alive, like the one of the cache */
	CLSID clsid;
	static_kind picture;
	BOOL linked, loaded;
	IClassFactory *factory; /* makes the object instead of the program the registry names */
	IUnknown *cache;
	IDataObject *cached;
	IPersistStorage *cache_persist;
	IOleCacheControl *control;
	IOleObject *server;
	IDataObject *server_data;
	IPersistStorage *server_persist;
	DWORD object_connection, data_connection;
	IOleClientSite *site;
	LPOLESTR application, document;
	IStorage *storage;
	IOleAdviseHolder *listeners;
	IDataAdviseHolder *data_listeners;
	IMoniker *source;
	DWORD update;
	BOOL dirty;
} handler;

#define SELF(iface, member) CONTAINING_RECORD(iface, handler, member)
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

OUTER_CALLS(object, IOleObject, object)
OUTER_CALLS(runnable, IRunnableObject, runnable)
OUTER_CALLS(data, IDataObject, data)
OUTER_CALLS(persist, IPersistStorage, persist)
OUTER_CALLS(link, IOleLink, link)

static const WCHAR ole_stream[] = L"\001Ole";

/* --- Running. --- */

/* A member that holds a reference to an object, of whichever interface, which is why it is read and written as bytes. */
static void hold(void *member, void *object)
{
	IUnknown *before;
	CopyMemory(&before, member, sizeof before);
	if (object)
		IUnknown_AddRef((IUnknown *)object);
	CopyMemory(member, &object, sizeof object);
	if (before)
		IUnknown_Release(before);
}

static void release(void *member)
{
	hold(member, NULL);
}
