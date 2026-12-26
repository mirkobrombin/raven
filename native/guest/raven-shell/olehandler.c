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

static HRESULT WINAPI inner_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
	handler *self = SELF(iface, inner);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualIID(iid, &IID_IUnknown))
		*out = &self->inner;
	else if (IsEqualIID(iid, &IID_IOleObject))
		*out = &self->object;
	else if (IsEqualIID(iid, &IID_IRunnableObject))
		*out = &self->runnable;
	else if (IsEqualIID(iid, &IID_IDataObject))
		*out = &self->data;
	else if (IsEqualIID(iid, &IID_IPersist) || IsEqualIID(iid, &IID_IPersistStorage))
		*out = &self->persist;
	else if (IsEqualIID(iid, &IID_IOleLink) && self->linked)
		*out = &self->link;
	else if (IsEqualIID(iid, &IID_IViewObject) || IsEqualIID(iid, &IID_IViewObject2) || IsEqualIID(iid, &IID_IOleCache) || IsEqualIID(iid, &IID_IOleCache2) ||
		IsEqualIID(iid, &IID_IOleCacheControl))
		return IUnknown_QueryInterface(self->cache, iid, out);
	if (!*out)
		/* Any other interface is of the program, when it runs. */
		return self->server ? IOleObject_QueryInterface(self->server, iid, out) : E_NOINTERFACE;
	IUnknown_AddRef((IUnknown *)*out);
	return S_OK;
}

static ULONG WINAPI inner_AddRef(IUnknown *iface)
{
	return InterlockedIncrement(&SELF(iface, inner)->refs);
}

static ULONG WINAPI inner_Release(IUnknown *iface)
{
	handler *self = SELF(iface, inner);
	const LONG refs = InterlockedDecrement(&self->refs);
	if (refs)
		return refs;
	/* What is let go of may hold and release the outer object once more. */
	self->refs = 1;
	self->outer = &self->inner;
	IUnknown_AddRef(&self->inner);
	stop(self);
	release(&self->cache);
	release(&self->factory);
	release(&self->site);
	release(&self->storage);
	release(&self->listeners);
	release(&self->data_listeners);
	release(&self->source);
	CoTaskMemFree(self->application);
	CoTaskMemFree(self->document);
	HeapFree(GetProcessHeap(), 0, self);
	return 0;
}

/* --- What the object that runs says. --- */

static HRESULT WINAPI sink_QueryInterface(IAdviseSink *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IAdviseSink) ? iface : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI sink_AddRef(IAdviseSink *iface)
{
	return 2;
}

static ULONG WINAPI sink_Release(IAdviseSink *iface)
{
	return 1;
}

static void WINAPI sink_OnDataChange(IAdviseSink *iface, FORMATETC *format, STGMEDIUM *medium)
{
	handler *self = SELF(iface, sink);
	if (self->data_listeners)
		IDataAdviseHolder_SendOnDataChange(self->data_listeners, &self->data, 0, 0);
}

static void WINAPI sink_OnViewChange(IAdviseSink *iface, DWORD aspect, LONG index)
{
}

static void WINAPI sink_OnRename(IAdviseSink *iface, IMoniker *name)
{
	handler *self = SELF(iface, sink);
	if (self->linked)
		hold(&self->source, name);
	if (self->listeners)
		IOleAdviseHolder_SendOnRename(self->listeners, name);
}

static void WINAPI sink_OnSave(IAdviseSink *iface)
{
	handler *self = SELF(iface, sink);
	if (self->listeners)
		IOleAdviseHolder_SendOnSave(self->listeners);
}

static void WINAPI sink_OnClose(IAdviseSink *iface)
{
	handler *self = SELF(iface, sink);
	IUnknown *outer = self->outer;
	IUnknown_AddRef(outer);
	if (self->listeners)
		IOleAdviseHolder_SendOnClose(self->listeners);
	stop(self);
	IUnknown_Release(outer);
}

/* --- The object as the document sees it. --- */

static HRESULT WINAPI object_SetClientSite(IOleObject *iface, IOleClientSite *site)
{
	handler *self = SELF(iface, object);
	hold(&self->site, site);
	return self->server && !self->linked ? IOleObject_SetClientSite(self->server, site) : S_OK;
}

static HRESULT WINAPI object_GetClientSite(IOleObject *iface, IOleClientSite **out)
{
	handler *self = SELF(iface, object);
	if (!out)
		return E_POINTER;
	*out = self->site;
	if (*out)
		IOleClientSite_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI object_SetHostNames(IOleObject *iface, LPCOLESTR application, LPCOLESTR document)
{
	handler *self = SELF(iface, object);
	CoTaskMemFree(self->application);
	CoTaskMemFree(self->document);
	self->application = self->document = NULL;
	if (application)
		raven_task_text(application, &self->application);
	if (document)
		raven_task_text(document, &self->document);
	return self->server && !self->linked ? IOleObject_SetHostNames(self->server, application, document) : S_OK;
}

static HRESULT WINAPI object_Close(IOleObject *iface, DWORD save)
{
	handler *self = SELF(iface, object);
	HRESULT result = S_OK;
	if (!self->server)
		return S_OK;
	/* What a link leads to is not closed with the link. */
	if (!self->linked)
		result = IOleObject_Close(self->server, save);
	stop(self);
	return result;
}

static HRESULT WINAPI object_SetMoniker(IOleObject *iface, DWORD which, IMoniker *name)
{
	handler *self = SELF(iface, object);
	return self->server && !self->linked ? IOleObject_SetMoniker(self->server, which, name) : S_OK;
}

static HRESULT WINAPI object_GetMoniker(IOleObject *iface, DWORD assign, DWORD which, IMoniker **out)
{
	handler *self = SELF(iface, object);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->server && !self->linked)
		return IOleObject_GetMoniker(self->server, assign, which, out);
	return self->site ? IOleClientSite_GetMoniker(self->site, assign, which, out) : E_UNEXPECTED;
}

static HRESULT WINAPI object_InitFromData(IOleObject *iface, IDataObject *data, BOOL creation, DWORD reserved)
{
	handler *self = SELF(iface, object);
	return self->server ? IOleObject_InitFromData(self->server, data, creation, reserved) : OLE_E_NOTRUNNING;
}

static HRESULT WINAPI object_GetClipboardData(IOleObject *iface, DWORD reserved, IDataObject **out)
{
	handler *self = SELF(iface, object);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return self->server ? IOleObject_GetClipboardData(self->server, reserved, out) : OLE_E_NOTRUNNING;
}

static HRESULT WINAPI object_DoVerb(IOleObject *iface, LONG verb, MSG *message, IOleClientSite *site, LONG index, HWND parent, const RECT *position)
{
	handler *self = SELF(iface, object);
	if (self->picture)
		return OLE_E_STATIC;
	/* An object that only has to disappear need not start for it. */
	if (!self->server && (verb == OLEIVERB_HIDE || verb == OLEIVERB_DISCARDUNDOSTATE))
		return S_OK;
	const HRESULT result = run(self, NULL);
	return FAILED(result) ? result : IOleObject_DoVerb(self->server, verb, message, site, index, parent, position);
}

static HRESULT WINAPI object_EnumVerbs(IOleObject *iface, IEnumOLEVERB **out)
{
	handler *self = SELF(iface, object);
	if (!out)
		return E_POINTER;
	*out = NULL;
	const HRESULT result = self->server ? IOleObject_EnumVerbs(self->server, out) : OLE_S_USEREG;
	return result == OLE_S_USEREG ? self->picture ? OLEOBJ_E_NOVERBS : OleRegEnumVerbs(&self->clsid, out) : result;
}

static HRESULT WINAPI object_Update(IOleObject *iface)
{
	handler *self = SELF(iface, object);
	const BOOL ran = self->server != NULL;
	IOleCache2 *cache;
	HRESULT result = run(self, NULL);
	if (FAILED(result) || !self->server)
		return result;
	result = IOleObject_Update(self->server);
	if (SUCCEEDED(result) && self->server_data && SUCCEEDED(IUnknown_QueryInterface(self->cache, &IID_IOleCache2, (void **)&cache))) {
		IOleCache2_UpdateCache(cache, self->server_data, UPDFCACHE_ALL, NULL);
		IOleCache2_Release(cache);
	}
	if (!ran)
		object_Close(iface, OLECLOSE_SAVEIFDIRTY);
	return result;
}

static HRESULT WINAPI object_IsUpToDate(IOleObject *iface)
{
	handler *self = SELF(iface, object);
	return self->server ? IOleObject_IsUpToDate(self->server) : self->picture ? S_OK : OLE_E_NOTRUNNING;
}

static HRESULT WINAPI object_GetUserClassID(IOleObject *iface, CLSID *out)
{
	handler *self = SELF(iface, object);
	if (!out)
		return E_POINTER;
	if (self->server)
		return IOleObject_GetUserClassID(self->server, out);
	*out = self->clsid;
	return S_OK;
}

static HRESULT WINAPI object_GetUserType(IOleObject *iface, DWORD form, LPOLESTR *out)
{
	static const WCHAR *const pictures[] = {
		[STATIC_METAFILE] = L"Picture (Metafile)", [STATIC_DIB] = L"Picture (Device Independent Bitmap)", [STATIC_ENHANCED] = L"Picture (Enhanced Metafile)",
	};
	handler *self = SELF(iface, object);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->picture)
		return raven_task_text(pictures[self->picture], out);
	const HRESULT result = self->server ? IOleObject_GetUserType(self->server, form, out) : OLE_S_USEREG;
	return result == OLE_S_USEREG ? OleRegGetUserType(&self->clsid, form, out) : result;
}

static HRESULT WINAPI object_SetExtent(IOleObject *iface, DWORD aspect, SIZEL *size)
{
	handler *self = SELF(iface, object);
	return self->server ? IOleObject_SetExtent(self->server, aspect, size) : self->picture ? OLE_E_STATIC : OLE_E_NOTRUNNING;
}

static HRESULT WINAPI object_GetExtent(IOleObject *iface, DWORD aspect, SIZEL *size)
{
	handler *self = SELF(iface, object);
	IViewObject2 *view;
	if (!size)
		return E_POINTER;
	if (self->server)
		return IOleObject_GetExtent(self->server, aspect, size);
	HRESULT result = IUnknown_QueryInterface(self->cache, &IID_IViewObject2, (void **)&view);
	if (SUCCEEDED(result)) {
		result = IViewObject2_GetExtent(view, aspect, -1, NULL, size);
		IViewObject2_Release(view);
	}
	return result;
}

static HRESULT WINAPI object_Advise(IOleObject *iface, IAdviseSink *sink, DWORD *connection)
{
	handler *self = SELF(iface, object);
	if (!connection)
		return E_INVALIDARG;
	*connection = 0;
	const HRESULT result = self->listeners ? S_OK : CreateOleAdviseHolder(&self->listeners);
	return FAILED(result) ? result : IOleAdviseHolder_Advise(self->listeners, sink, connection);
}

static HRESULT WINAPI object_Unadvise(IOleObject *iface, DWORD connection)
{
	handler *self = SELF(iface, object);
	return self->listeners ? IOleAdviseHolder_Unadvise(self->listeners, connection) : OLE_E_NOCONNECTION;
}

static HRESULT WINAPI object_EnumAdvise(IOleObject *iface, IEnumSTATDATA **out)
{
	handler *self = SELF(iface, object);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return self->listeners ? IOleAdviseHolder_EnumAdvise(self->listeners, out) : S_OK;
}

static HRESULT WINAPI object_GetMiscStatus(IOleObject *iface, DWORD aspect, DWORD *out)
{
	handler *self = SELF(iface, object);
	if (!out)
		return E_POINTER;
	*out = 0;
	if (self->picture) {
		*out = OLEMISC_STATIC | OLEMISC_CANTLINKINSIDE;
		return S_OK;
	}
	HRESULT result = self->server ? IOleObject_GetMiscStatus(self->server, aspect, out) : OLE_S_USEREG;
	if (result == OLE_S_USEREG)
		result = OleRegGetMiscStatus(&self->clsid, aspect, out);
	if (self->linked) {
		*out |= OLEMISC_ISLINKOBJECT | OLEMISC_CANTLINKINSIDE;
		result = S_OK;
	}
	return result;
}

static HRESULT WINAPI object_SetColorScheme(IOleObject *iface, LOGPALETTE *palette)
{
	handler *self = SELF(iface, object);
	return self->server ? IOleObject_SetColorScheme(self->server, palette) : OLE_E_NOTRUNNING;
}

/* --- Its running. --- */

static HRESULT WINAPI runnable_GetRunningClass(IRunnableObject *iface, CLSID *out)
{
	handler *self = SELF(iface, runnable);
	if (!out)
		return E_POINTER;
	*out = self->clsid;
	return self->server ? S_OK : E_UNEXPECTED;
}

static HRESULT WINAPI runnable_Run(IRunnableObject *iface, IBindCtx *context)
{
	return run(SELF(iface, runnable), context);
}

static BOOL WINAPI runnable_IsRunning(IRunnableObject *iface)
{
	return SELF(iface, runnable)->server != NULL;
}

static HRESULT WINAPI runnable_LockRunning(IRunnableObject *iface, BOOL lock, BOOL last_closes)
{
	handler *self = SELF(iface, runnable);
	return self->server ? CoLockObjectExternal((IUnknown *)self->server, lock, last_closes) : lock ? run(self, NULL) : S_OK;
}

static HRESULT WINAPI runnable_SetContainedObject(IRunnableObject *iface, BOOL contained)
{
	return S_OK;
}

/* --- Its data. --- */

static HRESULT WINAPI data_GetData(IDataObject *iface, FORMATETC *format, STGMEDIUM *medium)
{
	handler *self = SELF(iface, data);
	const HRESULT result = IDataObject_GetData(self->cached, format, medium);
	return FAILED(result) && self->server_data ? IDataObject_GetData(self->server_data, format, medium) : FAILED(result) && !self->picture ? OLE_E_NOTRUNNING : result;
}

static HRESULT WINAPI data_GetDataHere(IDataObject *iface, FORMATETC *format, STGMEDIUM *medium)
{
	handler *self = SELF(iface, data);
	return self->server_data ? IDataObject_GetDataHere(self->server_data, format, medium) : OLE_E_NOTRUNNING;
}

static HRESULT WINAPI data_QueryGetData(IDataObject *iface, FORMATETC *format)
{
	handler *self = SELF(iface, data);
	const HRESULT result = IDataObject_QueryGetData(self->cached, format);
	return FAILED(result) && self->server_data ? IDataObject_QueryGetData(self->server_data, format) : result;
}

static HRESULT WINAPI data_GetCanonicalFormatEtc(IDataObject *iface, FORMATETC *format, FORMATETC *out)
{
	handler *self = SELF(iface, data);
	return self->server_data ? IDataObject_GetCanonicalFormatEtc(self->server_data, format, out) : OLE_E_NOTRUNNING;
}

static HRESULT WINAPI data_SetData(IDataObject *iface, FORMATETC *format, STGMEDIUM *medium, BOOL given)
{
	handler *self = SELF(iface, data);
	return self->server_data ? IDataObject_SetData(self->server_data, format, medium, given) : IDataObject_SetData(self->cached, format, medium, given);
}

static HRESULT WINAPI data_EnumFormatEtc(IDataObject *iface, DWORD direction, IEnumFORMATETC **out)
{
	handler *self = SELF(iface, data);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->server_data)
		return IDataObject_EnumFormatEtc(self->server_data, direction, out);
	return self->picture ? IDataObject_EnumFormatEtc(self->cached, direction, out) : OleRegEnumFormatEtc(&self->clsid, direction, out);
}

static HRESULT WINAPI data_DAdvise(IDataObject *iface, FORMATETC *format, DWORD flags, IAdviseSink *sink, DWORD *connection)
{
	handler *self = SELF(iface, data);
	const HRESULT result = self->data_listeners ? S_OK : CreateDataAdviseHolder(&self->data_listeners);
	return FAILED(result) ? result : IDataAdviseHolder_Advise(self->data_listeners, iface, format, flags, sink, connection);
}

static HRESULT WINAPI data_DUnadvise(IDataObject *iface, DWORD connection)
{
	handler *self = SELF(iface, data);
	return self->data_listeners ? IDataAdviseHolder_Unadvise(self->data_listeners, connection) : OLE_E_NOCONNECTION;
}

static HRESULT WINAPI data_EnumDAdvise(IDataObject *iface, IEnumSTATDATA **out)
{
	handler *self = SELF(iface, data);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return self->data_listeners ? IDataAdviseHolder_EnumAdvise(self->data_listeners, out) : S_OK;
}

/* --- Its storage. --- */

/* The start of the stream "\1Ole" of [MS-OLEDS]: what every object has, and the source of a link after it. */
typedef struct {
	DWORD version, linked, update, reserved, reserved_source;
} ole_header;

/* A moniker after its size, which is 0 for none. */
static HRESULT save_source(IStream *stream, IMoniker *source)
{
	LARGE_INTEGER to = {{0}};
	ULARGE_INTEGER start, end;
	DWORD size = 0;
	HRESULT result = raven_write(stream, &size, 4);
	if (FAILED(result) || !source)
		return result;
	IStream_Seek(stream, to, STREAM_SEEK_CUR, &start);
	result = OleSaveToStream((IPersistStream *)source, stream);
	if (FAILED(result))
		return result;
	IStream_Seek(stream, to, STREAM_SEEK_CUR, &end);
	size = (DWORD)(end.QuadPart - start.QuadPart);
	to.QuadPart = start.QuadPart - 4;
	IStream_Seek(stream, to, STREAM_SEEK_SET, NULL);
	result = raven_write(stream, &size, 4);
	to.QuadPart = end.QuadPart;
	IStream_Seek(stream, to, STREAM_SEEK_SET, NULL);
	return result;
}

static HRESULT load_source(IStream *stream, IMoniker **out)
{
	LARGE_INTEGER to = {{0}};
	ULARGE_INTEGER start;
	DWORD size;
	HRESULT result = raven_read(stream, &size, 4);
	*out = NULL;
	if (FAILED(result) || !size)
		return result;
	IStream_Seek(stream, to, STREAM_SEEK_CUR, &start);
	result = OleLoadFromStream(stream, &IID_IMoniker, (void **)out);
	to.QuadPart = start.QuadPart + size;
	IStream_Seek(stream, to, STREAM_SEEK_SET, NULL);
	return result;
}

static HRESULT save_link(handler *self, IStorage *storage)
{
	const ole_header header = {0x02000001, 1, self->update};
	const DWORD mark = 0xffffffff, none[8] = {0};
	IStream *stream;
	HRESULT result = IStorage_CreateStream(storage, ole_stream, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stream);
	if (FAILED(result))
		return result;
	result = raven_write(stream, &header, sizeof header);
	if (SUCCEEDED(result))
		result = save_source(stream, NULL);
	if (SUCCEEDED(result))
		result = save_source(stream, self->source);
	if (SUCCEEDED(result))
		result = raven_write(stream, &mark, 4);
	if (SUCCEEDED(result))
		result = raven_write(stream, &self->clsid, sizeof self->clsid);
	/* No name of its own, and none of the three times. */
	if (SUCCEEDED(result))
		result = raven_write(stream, none, sizeof none);
	IStream_Release(stream);
	return result;
}

static HRESULT load_link(handler *self, IStorage *storage)
{
	IMoniker *nearer = NULL, *whole = NULL;
	ole_header header;
	IStream *stream;
	HRESULT result = IStorage_OpenStream(storage, ole_stream, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream);
	if (FAILED(result))
		return result;
	result = raven_read(stream, &header, sizeof header);
	if (SUCCEEDED(result) && header.linked & 1) {
		const LARGE_INTEGER past = {{header.reserved_source}};
		self->update = header.update;
		IStream_Seek(stream, past, STREAM_SEEK_CUR, NULL);
		result = load_source(stream, &nearer);
		if (SUCCEEDED(result))
			result = load_source(stream, &whole);
		hold(&self->source, whole ? whole : nearer);
		release(&nearer);
		release(&whole);
	}
	IStream_Release(stream);
	return result;
}

static HRESULT WINAPI persist_GetClassID(IPersistStorage *iface, CLSID *out)
{
	handler *self = SELF(iface, persist);
	if (!out)
		return E_POINTER;
	/* The class is that of the storage, which a new one does not have yet. */
	STATSTG stat = {0};
	if (!self->linked && self->storage && SUCCEEDED(IStorage_Stat(self->storage, &stat, STATFLAG_NONAME)))
		*out = stat.clsid;
	else
		*out = self->linked ? raven_link_class : self->clsid;
	return S_OK;
}

static HRESULT WINAPI persist_IsDirty(IPersistStorage *iface)
{
	handler *self = SELF(iface, persist);
	if (self->dirty || IPersistStorage_IsDirty(self->cache_persist) == S_OK)
		return S_OK;
	return self->server_persist ? IPersistStorage_IsDirty(self->server_persist) : S_FALSE;
}

/* The stream every embedded object has: the version of its form, then flags, when to update a link, a reserved number and the size of
 * the moniker of a link, all of which are 0 for an object that is not one. */
static HRESULT mark_embedded(IStorage *storage)
{
	static const DWORD head[5] = {0x02000001};
	IStream *stream;
	HRESULT result = IStorage_CreateStream(storage, ole_stream, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stream);
	if (FAILED(result))
		return result;
	result = raven_write(stream, head, sizeof head);
	IStream_Release(stream);
	return result;
}

static HRESULT WINAPI persist_InitNew(IPersistStorage *iface, IStorage *storage)
{
	handler *self = SELF(iface, persist);
	HRESULT result = IPersistStorage_InitNew(self->cache_persist, storage);
	if (SUCCEEDED(result) && !self->linked)
		result = mark_embedded(storage);
	if (SUCCEEDED(result) && self->server_persist)
		result = IPersistStorage_InitNew(self->server_persist, storage);
	if (SUCCEEDED(result))
		hold(&self->storage, storage);
	return result;
}

static HRESULT WINAPI persist_Load(IPersistStorage *iface, IStorage *storage)
{
	handler *self = SELF(iface, persist);
	HRESULT result = IPersistStorage_Load(self->cache_persist, storage);
	if (SUCCEEDED(result) && self->linked)
		result = load_link(self, storage);
	if (SUCCEEDED(result) && self->server_persist)
		result = IPersistStorage_Load(self->server_persist, storage);
	if (FAILED(result))
		return result;
	hold(&self->storage, storage);
	self->loaded = TRUE;
	return result;
}

/* What the program did not touch is copied when the object goes to another storage. */
static HRESULT WINAPI persist_Save(IPersistStorage *iface, IStorage *storage, BOOL same)
{
	handler *self = SELF(iface, persist);
	HRESULT result = S_OK;
	if (!storage)
		return E_INVALIDARG;
	if (!same && self->storage && !self->server_persist)
		result = IStorage_CopyTo(self->storage, 0, NULL, NULL, storage);
	if (SUCCEEDED(result))
		result = IPersistStorage_Save(self->cache_persist, storage, same);
	if (SUCCEEDED(result) && self->linked)
		result = save_link(self, storage);
	if (SUCCEEDED(result) && self->server_persist)
		result = IPersistStorage_Save(self->server_persist, storage, same);
	if (SUCCEEDED(result) && same) {
		self->dirty = FALSE;
		self->loaded = TRUE;
	}
	return result;
}

static HRESULT WINAPI persist_SaveCompleted(IPersistStorage *iface, IStorage *storage)
{
	handler *self = SELF(iface, persist);
	HRESULT result = IPersistStorage_SaveCompleted(self->cache_persist, storage);
	if (SUCCEEDED(result) && self->server_persist)
		result = IPersistStorage_SaveCompleted(self->server_persist, storage);
	if (storage)
		hold(&self->storage, storage);
	return result;
}

static HRESULT WINAPI persist_HandsOffStorage(IPersistStorage *iface)
{
	handler *self = SELF(iface, persist);
	IPersistStorage_HandsOffStorage(self->cache_persist);
	if (self->server_persist)
		IPersistStorage_HandsOffStorage(self->server_persist);
	release(&self->storage);
	return S_OK;
}

/* --- Its source. --- */

static HRESULT WINAPI link_SetUpdateOptions(IOleLink *iface, DWORD options)
{
	handler *self = SELF(iface, link);
	if (options != OLEUPDATE_ALWAYS && options != OLEUPDATE_ONCALL)
		return E_INVALIDARG;
	self->update = options;
	self->dirty = TRUE;
	return S_OK;
}

static HRESULT WINAPI link_GetUpdateOptions(IOleLink *iface, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = SELF(iface, link)->update;
	return S_OK;
}

static HRESULT WINAPI link_SetSourceMoniker(IOleLink *iface, IMoniker *source, REFCLSID clsid)
{
	handler *self = SELF(iface, link);
	stop(self);
	hold(&self->source, source);
	self->clsid = clsid && source ? *clsid : raven_link_class;
	self->dirty = TRUE;
	return S_OK;
}

static HRESULT WINAPI link_GetSourceMoniker(IOleLink *iface, IMoniker **out)
{
	handler *self = SELF(iface, link);
	if (!out)
		return E_POINTER;
	*out = self->source;
	if (!*out)
		return MK_E_UNAVAILABLE;
	IMoniker_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI link_SetSourceDisplayName(IOleLink *iface, LPCOLESTR name)
{
	IBindCtx *context;
	IMoniker *source;
	ULONG eaten;
	HRESULT result = CreateBindCtx(0, &context);
	if (FAILED(result))
		return result;
	result = MkParseDisplayName(context, name, &eaten, &source);
	IBindCtx_Release(context);
	if (FAILED(result))
		return result;
	result = link_SetSourceMoniker(iface, source, NULL);
	IMoniker_Release(source);
	return result;
}

static HRESULT WINAPI link_GetSourceDisplayName(IOleLink *iface, LPOLESTR *out)
{
	handler *self = SELF(iface, link);
	IBindCtx *context;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!self->source)
		return E_FAIL;
	HRESULT result = CreateBindCtx(0, &context);
	if (FAILED(result))
		return result;
	result = IMoniker_GetDisplayName(self->source, context, NULL, out);
	IBindCtx_Release(context);
	return result;
}

static HRESULT WINAPI link_BindToSource(IOleLink *iface, DWORD flags, IBindCtx *context)
{
	handler *self = SELF(iface, link);
	CLSID clsid;
	HRESULT result = run(self, context);
	if (FAILED(result) || FAILED(IOleObject_GetUserClassID(self->server, &clsid)) || IsEqualCLSID(&clsid, &self->clsid))
		return result;
	/* The source is of another class than when the link was made. */
	if (!IsEqualCLSID(&self->clsid, &raven_link_class) && !(flags & OLELINKBIND_EVENIFCLASSDIFF)) {
		stop(self);
		return OLE_E_CLASSDIFF;
	}
	self->clsid = clsid;
	self->dirty = TRUE;
	return result;
}

static HRESULT WINAPI link_BindIfRunning(IOleLink *iface)
{
	handler *self = SELF(iface, link);
	IBindCtx *context;
	if (self->server)
		return S_OK;
	if (!self->source)
		return MK_E_UNAVAILABLE;
	HRESULT result = CreateBindCtx(0, &context);
	if (FAILED(result))
		return result;
	result = IMoniker_IsRunning(self->source, context, NULL, NULL) == S_OK ? link_BindToSource(iface, 0, context) : MK_E_UNAVAILABLE;
	IBindCtx_Release(context);
	return result;
}

static HRESULT WINAPI link_GetBoundSource(IOleLink *iface, IUnknown **out)
{
	handler *self = SELF(iface, link);
	if (!out)
		return E_POINTER;
	*out = (IUnknown *)self->server;
	if (!*out)
		return E_FAIL;
	IUnknown_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI link_UnbindSource(IOleLink *iface)
{
	stop(SELF(iface, link));
	return S_OK;
}

static HRESULT WINAPI link_Update(IOleLink *iface, IBindCtx *context)
{
	handler *self = SELF(iface, link);
	const HRESULT result = run(self, context);
	return FAILED(result) ? result : object_Update(&self->object);
}

static IUnknownVtbl inner_table = {inner_QueryInterface, inner_AddRef, inner_Release};
static IOleObjectVtbl object_table = {object_QueryInterface, object_AddRef, object_Release, object_SetClientSite, object_GetClientSite, object_SetHostNames,
	object_Close, object_SetMoniker, object_GetMoniker, object_InitFromData, object_GetClipboardData, object_DoVerb, object_EnumVerbs, object_Update,
	object_IsUpToDate, object_GetUserClassID, object_GetUserType, object_SetExtent, object_GetExtent, object_Advise, object_Unadvise, object_EnumAdvise,
	object_GetMiscStatus, object_SetColorScheme};
static IRunnableObjectVtbl runnable_table = {runnable_QueryInterface, runnable_AddRef, runnable_Release, runnable_GetRunningClass, runnable_Run,
	runnable_IsRunning, runnable_LockRunning, runnable_SetContainedObject};
static IDataObjectVtbl data_table = {data_QueryInterface, data_AddRef, data_Release, data_GetData, data_GetDataHere, data_QueryGetData, data_GetCanonicalFormatEtc,
	data_SetData, data_EnumFormatEtc, data_DAdvise, data_DUnadvise, data_EnumDAdvise};
static IPersistStorageVtbl persist_table = {persist_QueryInterface, persist_AddRef, persist_Release, persist_GetClassID, persist_IsDirty, persist_InitNew, persist_Load,
	persist_Save, persist_SaveCompleted, persist_HandsOffStorage};
static IOleLinkVtbl link_table = {link_QueryInterface, link_AddRef, link_Release, link_SetUpdateOptions, link_GetUpdateOptions, link_SetSourceMoniker,
	link_GetSourceMoniker, link_SetSourceDisplayName, link_GetSourceDisplayName, link_BindToSource, link_BindIfRunning, link_GetBoundSource, link_UnbindSource,
	link_Update};
static IAdviseSinkVtbl sink_table = {sink_QueryInterface, sink_AddRef, sink_Release, sink_OnDataChange, sink_OnViewChange, sink_OnRename, sink_OnSave, sink_OnClose};

/* An interface of the cache, whose reference the handler does not keep: it is one of its own, as the cache belongs to it. */
static HRESULT borrow(handler *self, REFIID iid, void **out)
{
	const HRESULT result = IUnknown_QueryInterface(self->cache, iid, out);
	if (SUCCEEDED(result))
		IUnknown_Release(self->outer);
	return result;
}

HRESULT WINAPI OleCreateEmbeddingHelper(REFCLSID clsid, LPUNKNOWN outer, DWORD flags, LPCLASSFACTORY factory, REFIID iid, LPVOID *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!clsid || (outer && !IsEqualIID(iid, &IID_IUnknown)) || (flags & EMBDHLP_INPROC_SERVER && !factory))
		return E_INVALIDARG;
	handler *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->inner.lpVtbl = &inner_table;
	self->object.lpVtbl = &object_table;
	self->runnable.lpVtbl = &runnable_table;
	self->data.lpVtbl = &data_table;
	self->persist.lpVtbl = &persist_table;
	self->link.lpVtbl = &link_table;
	self->sink.lpVtbl = &sink_table;
	self->refs = 1;
	self->outer = outer ? outer : &self->inner;
	self->clsid = *clsid;
	self->picture = raven_static_class(clsid);
	self->linked = IsEqualCLSID(clsid, &raven_link_class);
	self->update = OLEUPDATE_ALWAYS;
	if (flags & EMBDHLP_INPROC_SERVER)
		hold(&self->factory, factory);
	HRESULT result = CreateDataCache(self->outer, clsid, &IID_IUnknown, (void **)&self->cache);
	if (SUCCEEDED(result))
		result = borrow(self, &IID_IDataObject, (void **)&self->cached);
	if (SUCCEEDED(result))
		result = borrow(self, &IID_IPersistStorage, (void **)&self->cache_persist);
	if (SUCCEEDED(result))
		result = borrow(self, &IID_IOleCacheControl, (void **)&self->control);
	if (SUCCEEDED(result))
		result = IUnknown_QueryInterface(&self->inner, iid, out);
	IUnknown_Release(&self->inner);
	return result;
}

HRESULT WINAPI OleCreateDefaultHandler(REFCLSID clsid, LPUNKNOWN outer, REFIID iid, LPVOID *out)
{
	return OleCreateEmbeddingHelper(clsid, outer, EMBDHLP_INPROC_HANDLER | EMBDHLP_CREATENOW, NULL, iid, out);
}
