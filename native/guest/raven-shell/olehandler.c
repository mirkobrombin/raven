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

/* Lets go of the object that ran. The pictures the cache has are what is left of it. */
static void stop(handler *self)
{
	IOleObject *server = self->server;
	if (!server)
		return;
	IUnknown_AddRef(self->outer);
	self->server = NULL;
	IOleCacheControl_OnStop(self->control);
	if (self->data_connection)
		IDataObject_DUnadvise(self->server_data, self->data_connection);
	if (self->object_connection)
		IOleObject_Unadvise(server, self->object_connection);
	self->data_connection = self->object_connection = 0;
	release(&self->server_data);
	release(&self->server_persist);
	IOleObject_Release(server);
	IUnknown_Release(self->outer);
}

/* The object itself: from its source, from the factory of its class, or from the program of the class. */
static HRESULT make_server(handler *self, IBindCtx *context, IOleObject **out)
{
	if (!self->linked)
		return self->factory ? IClassFactory_CreateInstance(self->factory, NULL, &IID_IOleObject, (void **)out) :
			CoCreateInstance(&self->clsid, NULL, CLSCTX_LOCAL_SERVER, &IID_IOleObject, (void **)out);
	if (!self->source)
		return MK_E_UNAVAILABLE;
	return context ? IMoniker_BindToObject(self->source, context, NULL, &IID_IOleObject, (void **)out) : BindMoniker(self->source, 0, &IID_IOleObject, (void **)out);
}

/* Gives the object the storage of the document; what a link leads to has its own. */
static HRESULT load_server(handler *self)
{
	if (self->linked || !self->storage || FAILED(IOleObject_QueryInterface(self->server, &IID_IPersistStorage, (void **)&self->server_persist)))
		return S_OK;
	return self->loaded ? IPersistStorage_Load(self->server_persist, self->storage) : IPersistStorage_InitNew(self->server_persist, self->storage);
}

static HRESULT run(handler *self, IBindCtx *context)
{
	static const FORMATETC any = {0, NULL, (DWORD)-1, -1, (DWORD)-1};
	FORMATETC format = any;
	if (self->server || self->picture)
		return S_OK;
	HRESULT result = make_server(self, context, &self->server);
	if (FAILED(result)) {
		self->server = NULL;
		return result;
	}
	result = load_server(self);
	if (FAILED(result)) {
		stop(self);
		return result;
	}
	if (!self->linked) {
		if (self->site)
			IOleObject_SetClientSite(self->server, self->site);
		if (self->application)
			IOleObject_SetHostNames(self->server, self->application, self->document);
	}
	if (FAILED(IOleObject_Advise(self->server, &self->sink, &self->object_connection)))
		self->object_connection = 0;
	if (FAILED(IOleObject_QueryInterface(self->server, &IID_IDataObject, (void **)&self->server_data)))
		return S_OK;
	if (FAILED(IDataObject_DAdvise(self->server_data, &format, ADVF_NODATA, &self->sink, &self->data_connection)))
		self->data_connection = 0;
	IOleCacheControl_OnRun(self->control, self->server_data);
	return S_OK;
}

/* --- The object. --- */
