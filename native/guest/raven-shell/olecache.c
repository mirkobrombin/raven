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
	DWORD frozen; /* the number of the freeze, or 0; what comes meanwhile waits below */
	FORMATETC next_format;
	STGMEDIUM next_medium;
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
	DWORD last, last_freeze, view_aspect, view_flags;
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
	if (item->next_medium.tymed != TYMED_NULL)
		ReleaseStgMedium(&item->next_medium);
	HeapFree(GetProcessHeap(), 0, item);
}

static entry *new_entry(data_cache *self, const FORMATETC *format, DWORD flags)
{
	entry **at = &self->entries, *item = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *item);
	if (!item)
		return NULL;
	while (*at)
		at = &(*at)->next;
	*at = item;
	item->format = *format;
	item->format.ptd = NULL;
	item->flags = flags;
	item->id = ++self->last;
	return item;
}

/* The entry of a format. A bitmap is kept as a device independent one, and answers for both. */
static entry *find_entry(data_cache *self, const FORMATETC *format)
{
	const CLIPFORMAT wanted = format->cfFormat == CF_BITMAP ? CF_DIB : format->cfFormat;
	entry *item;
	for (item = self->entries; item; item = item->next)
		if (item->format.dwAspect == format->dwAspect && item->format.lindex == format->lindex && (wanted ? item->format.cfFormat == wanted : item->view))
			return item;
	return NULL;
}

/* The entry with a picture of an aspect. */
static entry *visible_entry(data_cache *self, DWORD aspect)
{
	entry *item;
	for (item = self->entries; item; item = item->next)
		if (item->format.dwAspect == aspect && item->medium.tymed != TYMED_NULL && raven_picture_medium(item->format.cfFormat))
			return item;
	return NULL;
}

static void view_changed(data_cache *self, DWORD aspect)
{
	IAdviseSink *viewer = self->viewer;
	self->dirty = TRUE;
	if (!viewer || !(self->view_aspect & aspect))
		return;
	IAdviseSink_AddRef(viewer);
	if (self->view_flags & ADVF_ONLYONCE) {
		self->viewer = NULL;
		IAdviseSink_Release(viewer);
	}
	IAdviseSink_OnViewChange(viewer, aspect, -1);
	IAdviseSink_Release(viewer);
}

static void take(data_cache *self, entry *item, const FORMATETC *format, const STGMEDIUM *kept)
{
	clear_medium(item);
	item->medium = *kept;
	item->format.cfFormat = format->cfFormat == CF_BITMAP ? CF_DIB : format->cfFormat;
	item->format.tymed = kept->tymed;
	view_changed(self, item->format.dwAspect);
}

/* Keeps data in an entry: the medium itself when it is given away, else a copy of it. */
static HRESULT keep(data_cache *self, entry *item, const FORMATETC *format, STGMEDIUM *medium, BOOL given)
{
	STGMEDIUM kept;
	HRESULT result = S_OK;
	if (format->cfFormat == CF_BITMAP) {
		ZeroMemory(&kept, sizeof kept);
		kept.hGlobal = raven_dib_of(medium->hBitmap);
		if (!kept.hGlobal)
			return DV_E_STGMEDIUM;
		kept.tymed = TYMED_HGLOBAL;
		if (given)
			ReleaseStgMedium(medium);
	} else if (given && !medium->pUnkForRelease) {
		kept = *medium;
	} else {
		result = raven_copy_medium(format, medium, &kept);
		if (FAILED(result))
			return result;
		if (given)
			ReleaseStgMedium(medium);
	}
	if (!item->frozen) {
		take(self, item, format, &kept);
		return result;
	}
	if (item->next_medium.tymed != TYMED_NULL)
		ReleaseStgMedium(&item->next_medium);
	item->next_format = *format;
	item->next_medium = kept;
	return result;
}

static HRESULT fetch(data_cache *self, entry *item, IDataObject *object)
{
	static const CLIPFORMAT pictures[] = {CF_METAFILEPICT, CF_ENHMETAFILE, CF_DIB, CF_BITMAP};
	FORMATETC format = item->format;
	STGMEDIUM medium;
	ULONG index;
	HRESULT result = DV_E_FORMATETC;
	ZeroMemory(&medium, sizeof medium);
	if (!item->view || format.cfFormat) {
		result = IDataObject_GetData(object, &format, &medium);
		if (FAILED(result) && format.cfFormat == CF_DIB) {
			format.cfFormat = CF_BITMAP;
			format.tymed = TYMED_GDI;
			result = IDataObject_GetData(object, &format, &medium);
		}
	}
	for (index = 0; item->view && FAILED(result) && index < ARRAYSIZE(pictures); ++index) {
		format.cfFormat = pictures[index];
		format.tymed = raven_picture_medium(pictures[index]);
		result = IDataObject_GetData(object, &format, &medium);
	}
	if (FAILED(result))
		return result;
	result = keep(self, item, &format, &medium, TRUE);
	if (FAILED(result))
		ReleaseStgMedium(&medium);
	return result;
}

/* Listens to the object that runs for an entry. The first picture is asked for at once when the entry wants it; an object that takes no
 * listeners gives only that. */
static void follow(data_cache *self, entry *item)
{
	FORMATETC format = item->format;
	if (item->connection || !self->running)
		return;
	if (item->medium.tymed == TYMED_NULL || item->flags & ADVF_PRIMEFIRST)
		fetch(self, item, self->running);
	format = item->format;
	if (!format.cfFormat)
		format.tymed = (DWORD)-1;
	if (FAILED(IDataObject_DAdvise(self->running, &format, item->flags & ~(DWORD)(ADVF_PRIMEFIRST | ADVF_ONLYONCE), &self->sink, &item->connection)))
		item->connection = 0;
}

static void stop_following(data_cache *self)
{
	entry *item;
	for (item = self->entries; item; item = item->next) {
		if (item->connection && self->running)
			IDataObject_DUnadvise(self->running, item->connection);
		item->connection = 0;
	}
	self->running = NULL;
}

/* --- The object. --- */

static HRESULT WINAPI inner_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
	data_cache *self = SELF(iface, inner);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualIID(iid, &IID_IUnknown))
		*out = &self->inner;
	else if (IsEqualIID(iid, &IID_IDataObject))
		*out = &self->data;
	else if (IsEqualIID(iid, &IID_IPersist) || IsEqualIID(iid, &IID_IPersistStorage))
		*out = &self->persist;
	else if (IsEqualIID(iid, &IID_IViewObject) || IsEqualIID(iid, &IID_IViewObject2))
		*out = &self->view;
	else if (IsEqualIID(iid, &IID_IOleCache) || IsEqualIID(iid, &IID_IOleCache2))
		*out = &self->cache;
	else if (IsEqualIID(iid, &IID_IOleCacheControl))
		*out = &self->control;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef((IUnknown *)*out);
	return S_OK;
}

static ULONG WINAPI inner_AddRef(IUnknown *iface)
{
	return InterlockedIncrement(&SELF(iface, inner)->refs);
}

static ULONG WINAPI inner_Release(IUnknown *iface)
{
	data_cache *self = SELF(iface, inner);
	const LONG refs = InterlockedDecrement(&self->refs);
	if (refs)
		return refs;
	self->refs = 1;
	stop_following(self);
	while (self->entries)
		drop_entry(self, self->entries);
	if (self->storage)
		IStorage_Release(self->storage);
	if (self->viewer)
		IAdviseSink_Release(self->viewer);
	HeapFree(GetProcessHeap(), 0, self);
	return 0;
}

/* --- What the object says while it runs. --- */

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
	data_cache *self = SELF(iface, sink);
	entry *item = find_entry(self, format);
	if (!item)
		return;
	if (medium && medium->tymed != TYMED_NULL)
		keep(self, item, format, medium, FALSE);
	else if (self->running && !(item->flags & ADVF_NODATA))
		fetch(self, item, self->running);
	else
		view_changed(self, item->format.dwAspect);
}

static void WINAPI sink_OnViewChange(IAdviseSink *iface, DWORD aspect, LONG index)
{
}

static void WINAPI sink_OnRename(IAdviseSink *iface, IMoniker *name)
{
}

static void WINAPI sink_OnSave(IAdviseSink *iface)
{
}

static void WINAPI sink_OnClose(IAdviseSink *iface)
{
}

/* --- Data. --- */

static HRESULT WINAPI data_GetData(IDataObject *iface, FORMATETC *format, STGMEDIUM *medium)
{
	data_cache *self = SELF(iface, data);
	if (!format || !medium)
		return E_INVALIDARG;
	ZeroMemory(medium, sizeof *medium);
	entry *item = find_entry(self, format);
	if (!item)
		return DV_E_FORMATETC;
	if (item->medium.tymed == TYMED_NULL)
		return OLE_E_BLANK;
	if (format->cfFormat != CF_BITMAP)
		return format->tymed & item->medium.tymed ? raven_copy_medium(&item->format, &item->medium, medium) : DV_E_TYMED;
	const BITMAPINFOHEADER *header = format->tymed & TYMED_GDI ? GlobalLock(item->medium.hGlobal) : NULL;
	if (!header)
		return DV_E_TYMED;
	const RECTL whole = {0, 0, header->biWidth, header->biHeight < 0 ? -header->biHeight : header->biHeight};
	GlobalUnlock(item->medium.hGlobal);
	HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
	medium->hBitmap = CreateCompatibleBitmap(screen, whole.right, whole.bottom);
	HGDIOBJ before = SelectObject(dc, medium->hBitmap);
	const HRESULT result = raven_draw_picture(CF_DIB, &item->medium, dc, &whole);
	SelectObject(dc, before);
	DeleteDC(dc);
	ReleaseDC(NULL, screen);
	medium->tymed = TYMED_GDI;
	if (FAILED(result))
		ReleaseStgMedium(medium);
	return result;
}

static HRESULT WINAPI data_GetDataHere(IDataObject *iface, FORMATETC *format, STGMEDIUM *medium)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI data_QueryGetData(IDataObject *iface, FORMATETC *format)
{
	if (!format)
		return E_INVALIDARG;
	entry *item = find_entry(SELF(iface, data), format);
	return item ? item->medium.tymed == TYMED_NULL ? OLE_E_BLANK : S_OK : DV_E_FORMATETC;
}

static HRESULT WINAPI data_GetCanonicalFormatEtc(IDataObject *iface, FORMATETC *format, FORMATETC *out)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI data_SetData(IDataObject *iface, FORMATETC *format, STGMEDIUM *medium, BOOL given)
{
	return IOleCache2_SetData(&SELF(iface, data)->cache, format, medium, given);
}

static HRESULT WINAPI data_EnumFormatEtc(IDataObject *iface, DWORD direction, IEnumFORMATETC **out)
{
	data_cache *self = SELF(iface, data);
	FORMATETC formats[32];
	const entry *item;
	ULONG count = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (direction != DATADIR_GET)
		return E_NOTIMPL;
	for (item = self->entries; item && count < ARRAYSIZE(formats); item = item->next)
		if (item->medium.tymed != TYMED_NULL)
			formats[count++] = item->format;
	return raven_enum_formats(formats, count, out);
}

static HRESULT WINAPI data_DAdvise(IDataObject *iface, FORMATETC *format, DWORD flags, IAdviseSink *sink, DWORD *connection)
{
	return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT WINAPI data_DUnadvise(IDataObject *iface, DWORD connection)
{
	return OLE_E_NOCONNECTION;
}

static HRESULT WINAPI data_EnumDAdvise(IDataObject *iface, IEnumSTATDATA **out)
{
	return OLE_E_ADVISENOTSUPPORTED;
}

/* --- The storage. --- */

static void name_of_stream(ULONG number, WCHAR *name)
{
	lstrcpyW(name, L"\002OlePres000");
	name[8] = (WCHAR)('0' + number / 100 % 10);
	name[9] = (WCHAR)('0' + number / 10 % 10);
	name[10] = (WCHAR)('0' + number % 10);
}

static HRESULT WINAPI persist_GetClassID(IPersistStorage *iface, CLSID *out)
{
	if (!out)
		return E_POINTER;
	*out = SELF(iface, persist)->clsid;
	return S_OK;
}

static HRESULT WINAPI persist_IsDirty(IPersistStorage *iface)
{
	return SELF(iface, persist)->dirty ? S_OK : S_FALSE;
}

static void hold_storage(data_cache *self, IStorage *storage)
{
	if (storage)
		IStorage_AddRef(storage);
	if (self->storage)
		IStorage_Release(self->storage);
	self->storage = storage;
}

static HRESULT WINAPI persist_InitNew(IPersistStorage *iface, IStorage *storage)
{
	data_cache *self = SELF(iface, persist);
	if (self->storage)
		return CO_E_ALREADYINITIALIZED;
	hold_storage(self, storage);
	self->dirty = TRUE;
	return S_OK;
}

/* The bitmap file or the placeable metafile older programs keep a picture without a program as. */
static void load_contents(data_cache *self, IStorage *storage)
{
	const static_kind kind = raven_static_class(&self->clsid);
	FORMATETC format = {CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
	STGMEDIUM medium = {0};
	BITMAPFILEHEADER header;
	IStream *stream;
	STATSTG stat;
	if (kind != STATIC_DIB || find_entry(self, &format) || FAILED(IStorage_OpenStream(storage, L"CONTENTS", NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream)))
		return;
	if (SUCCEEDED(IStream_Stat(stream, &stat, STATFLAG_NONAME)) && SUCCEEDED(raven_read(stream, &header, sizeof header)) && header.bfType == 0x4d42) {
		const ULONG size = stat.cbSize.LowPart - sizeof header;
		medium.hGlobal = GlobalAlloc(GMEM_MOVEABLE, size);
		medium.tymed = TYMED_HGLOBAL;
		void *data = medium.hGlobal ? GlobalLock(medium.hGlobal) : NULL;
		entry *item = data && SUCCEEDED(raven_read(stream, data, size)) ? new_entry(self, &format, 0) : NULL;
		if (data)
			GlobalUnlock(medium.hGlobal);
		if (item)
			item->medium = medium;
		else if (medium.hGlobal)
			GlobalFree(medium.hGlobal);
	}
	IStream_Release(stream);
}

static HRESULT WINAPI persist_Load(IPersistStorage *iface, IStorage *storage)
{
	data_cache *self = SELF(iface, persist);
	WCHAR name[16];
	ULONG number;
	IStream *stream;
	if (!storage)
		return E_INVALIDARG;
	if (self->storage)
		return CO_E_ALREADYINITIALIZED;
	for (number = 0; number < 1000; ++number) {
		FORMATETC format;
		STGMEDIUM medium;
		DWORD flags;
		name_of_stream(number, name);
		if (FAILED(IStorage_OpenStream(storage, name, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream)))
			break;
		if (SUCCEEDED(raven_load_picture(stream, &format, &flags, &medium))) {
			entry *item = find_entry(self, &format);
			if (!item)
				item = new_entry(self, &format, flags);
			if (item) {
				clear_medium(item);
				item->medium = medium;
				item->view = !format.cfFormat;
			} else {
				ReleaseStgMedium(&medium);
			}
		}
		IStream_Release(stream);
	}
	load_contents(self, storage);
	hold_storage(self, storage);
	self->dirty = FALSE;
	return S_OK;
}

static HRESULT WINAPI persist_Save(IPersistStorage *iface, IStorage *storage, BOOL same)
{
	data_cache *self = SELF(iface, persist);
	WCHAR name[16];
	ULONG number = 0;
	const entry *item;
	IStream *stream;
	HRESULT result = S_OK;
	if (!storage)
		return E_INVALIDARG;
	if (same && !self->dirty)
		return S_OK;
	for (item = self->entries; item && SUCCEEDED(result); item = item->next) {
		if (item->flags & ADVFCACHE_NOHANDLER)
			continue;
		name_of_stream(number++, name);
		result = IStorage_CreateStream(storage, name, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stream);
		if (FAILED(result))
			break;
		result = raven_save_picture(stream, &item->format, item->flags, &item->medium);
		IStream_Release(stream);
	}
	/* What an earlier save left past the last picture is no longer of the object. */
	for (; SUCCEEDED(result) && number < 1000; ++number) {
		name_of_stream(number, name);
		if (FAILED(IStorage_DestroyElement(storage, name)))
			break;
	}
	if (SUCCEEDED(result) && same)
		self->dirty = FALSE;
	return result;
}

static HRESULT WINAPI persist_SaveCompleted(IPersistStorage *iface, IStorage *storage)
{
	if (storage)
		hold_storage(SELF(iface, persist), storage);
	return S_OK;
}

static HRESULT WINAPI persist_HandsOffStorage(IPersistStorage *iface)
{
	hold_storage(SELF(iface, persist), NULL);
	return S_OK;
}

/* --- The view. --- */

static HRESULT WINAPI view_Draw(IViewObject2 *iface, DWORD aspect, LONG index, void *about, DVTARGETDEVICE *device, HDC target, HDC dc, const RECTL *bounds,
	const RECTL *window, BOOL (STDMETHODCALLTYPE *go_on)(ULONG_PTR), ULONG_PTR value)
{
	data_cache *self = SELF(iface, view);
	if (!bounds)
		return E_INVALIDARG;
	const entry *item = visible_entry(self, aspect);
	if (!item)
		return OLE_E_BLANK;
	if (go_on && !go_on(value))
		return E_ABORT;
	return raven_draw_picture(item->format.cfFormat, &item->medium, dc, bounds);
}

static HRESULT WINAPI view_GetColorSet(IViewObject2 *iface, DWORD aspect, LONG index, void *about, DVTARGETDEVICE *device, HDC target, LOGPALETTE **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return visible_entry(SELF(iface, view), aspect) ? S_FALSE : OLE_E_BLANK;
}

/* A frozen picture stays as it is until it is let go, and then becomes the last one that came meanwhile. */
static HRESULT WINAPI view_Freeze(IViewObject2 *iface, DWORD aspect, LONG index, void *about, DWORD *out)
{
	data_cache *self = SELF(iface, view);
	entry *item = visible_entry(self, aspect);
	if (!item)
		return OLE_E_BLANK;
	const HRESULT result = item->frozen ? VIEW_S_ALREADY_FROZEN : S_OK;
	if (!item->frozen)
		item->frozen = ++self->last_freeze;
	if (out)
		*out = item->frozen;
	return result;
}

static HRESULT WINAPI view_Unfreeze(IViewObject2 *iface, DWORD number)
{
	data_cache *self = SELF(iface, view);
	entry *item = self->entries;
	while (item && (!number || item->frozen != number))
		item = item->next;
	if (!item)
		return OLE_E_NOCONNECTION;
	item->frozen = 0;
	if (item->next_medium.tymed != TYMED_NULL) {
		const STGMEDIUM next = item->next_medium;
		ZeroMemory(&item->next_medium, sizeof item->next_medium);
		take(self, item, &item->next_format, &next);
	}
	return S_OK;
}

static HRESULT WINAPI view_SetAdvise(IViewObject2 *iface, DWORD aspects, DWORD flags, IAdviseSink *sink)
{
	data_cache *self = SELF(iface, view);
	if (sink)
		IAdviseSink_AddRef(sink);
	if (self->viewer)
		IAdviseSink_Release(self->viewer);
	self->viewer = sink;
	self->view_aspect = aspects;
	self->view_flags = flags;
	if (sink && flags & ADVF_PRIMEFIRST)
		IAdviseSink_OnViewChange(sink, aspects, -1);
	return S_OK;
}

static HRESULT WINAPI view_GetAdvise(IViewObject2 *iface, DWORD *aspects, DWORD *flags, IAdviseSink **sink)
{
	data_cache *self = SELF(iface, view);
	if (aspects)
		*aspects = self->view_aspect;
	if (flags)
		*flags = self->view_flags;
	if (sink) {
		*sink = self->viewer;
		if (*sink)
			IAdviseSink_AddRef(*sink);
	}
	return S_OK;
}

static HRESULT WINAPI view_GetExtent(IViewObject2 *iface, DWORD aspect, LONG index, DVTARGETDEVICE *device, SIZEL *out)
{
	if (!out)
		return E_POINTER;
	out->cx = out->cy = 0;
	const entry *item = visible_entry(SELF(iface, view), aspect);
	return item && raven_picture_extent(item->format.cfFormat, &item->medium, out) ? S_OK : OLE_E_BLANK;
}

/* --- What is kept. --- */

static HRESULT WINAPI cache_Cache(IOleCache2 *iface, FORMATETC *format, DWORD flags, DWORD *connection)
{
	data_cache *self = SELF(iface, cache);
	FORMATETC wanted;
	if (!format)
		return E_INVALIDARG;
	wanted = *format;
	/* An icon is always kept as a metafile. */
	const BOOL any = !wanted.cfFormat;
	if (any && wanted.dwAspect == DVASPECT_ICON) {
		wanted.cfFormat = CF_METAFILEPICT;
		wanted.tymed = TYMED_MFPICT;
	}
	const DWORD medium = raven_picture_medium(wanted.cfFormat);
	const BOOL drawn = !wanted.cfFormat || (medium & wanted.tymed);
	if (!drawn && !(wanted.tymed & TYMED_HGLOBAL))
		return DV_E_TYMED;
	if (wanted.cfFormat == CF_BITMAP) {
		wanted.cfFormat = CF_DIB;
		wanted.tymed = TYMED_HGLOBAL;
	}
	entry *item = find_entry(self, &wanted);
	const BOOL known = item != NULL;
	if (!item)
		item = new_entry(self, &wanted, flags);
	if (!item)
		return E_OUTOFMEMORY;
	item->flags = flags;
	item->view = item->view || any;
	self->dirty = TRUE;
	if (connection)
		*connection = item->id;
	follow(self, item);
	return known ? CACHE_S_SAMECACHE : drawn ? S_OK : CACHE_S_FORMATETC_NOTSUPPORTED;
}

static HRESULT WINAPI cache_Uncache(IOleCache2 *iface, DWORD connection)
{
	data_cache *self = SELF(iface, cache);
	entry *item;
	for (item = self->entries; item; item = item->next)
		if (item->id == connection) {
			drop_entry(self, item);
			self->dirty = TRUE;
			return S_OK;
		}
	return OLE_E_NOCONNECTION;
}

static HRESULT WINAPI cache_EnumCache(IOleCache2 *iface, IEnumSTATDATA **out)
{
	data_cache *self = SELF(iface, cache);
	const entry *item;
	STATDATA rows[32];
	ULONG count = 0;
	if (!out)
		return E_POINTER;
	for (item = self->entries; item && count < ARRAYSIZE(rows); item = item->next) {
		const STATDATA row = {item->format, item->flags, NULL, item->id};
		rows[count++] = row;
	}
	return raven_enum_connections(rows, count, out);
}

static HRESULT WINAPI cache_UpdateCache(IOleCache2 *iface, IDataObject *object, DWORD which, void *reserved)
{
	data_cache *self = SELF(iface, cache);
	entry *item, *next;
	ULONG updated = 0, tried = 0;
	if (!object)
		object = self->running;
	if (!object)
		return OLE_E_NOTRUNNING;
	for (item = self->entries; item; item = next) {
		const BOOL blank = item->medium.tymed == TYMED_NULL;
		next = item->next;
		const DWORD kind = item->flags & ADVF_NODATA ? UPDFCACHE_NODATACACHE : item->flags & ADVFCACHE_ONSAVE ? UPDFCACHE_ONSAVECACHE :
			item->flags & ADVF_DATAONSTOP ? UPDFCACHE_ONSTOPCACHE : UPDFCACHE_NORMALCACHE;
		if (!(which & kind) && !(which & UPDFCACHE_IFBLANK && blank))
			continue;
		if (which & UPDFCACHE_ONLYIFBLANK && !blank)
			continue;
		++tried;
		updated += SUCCEEDED(fetch(self, item, object));
	}
	return tried && !updated ? CACHE_E_NOCACHE_UPDATED : updated < tried ? CACHE_S_SOMECACHES_NOTUPDATED : S_OK;
}

static HRESULT WINAPI cache_InitCache(IOleCache2 *iface, IDataObject *object)
{
	return object ? cache_UpdateCache(iface, object, UPDFCACHE_ALL, NULL) : E_INVALIDARG;
}

static HRESULT WINAPI cache_SetData(IOleCache2 *iface, FORMATETC *format, STGMEDIUM *medium, BOOL given)
{
	data_cache *self = SELF(iface, cache);
	entry *item;
	if (!format || !medium)
		return E_INVALIDARG;
	item = find_entry(self, format);
	for (entry *at = self->entries; !item && at; at = at->next)
		if (at->view && at->format.dwAspect == format->dwAspect && raven_picture_medium(format->cfFormat))
			item = at;
	return item ? keep(self, item, format, medium, given) : OLE_E_BLANK;
}

static HRESULT WINAPI cache_DiscardCache(IOleCache2 *iface, DWORD how)
{
	data_cache *self = SELF(iface, cache);
	entry *item;
	HRESULT result = S_OK;
	if (how == DISCARDCACHE_SAVEIFDIRTY && self->storage)
		result = persist_Save(&self->persist, self->storage, TRUE);
	for (item = self->entries; SUCCEEDED(result) && item; item = item->next)
		clear_medium(item);
	return result;
}

static HRESULT WINAPI control_OnRun(IOleCacheControl *iface, IDataObject *object)
{
	data_cache *self = SELF(iface, control);
	entry *item;
	if (self->running)
		return S_OK;
	self->running = object;
	for (item = self->entries; item; item = item->next)
		follow(self, item);
	return S_OK;
}

static HRESULT WINAPI control_OnStop(IOleCacheControl *iface)
{
	stop_following(SELF(iface, control));
	return S_OK;
}

static IUnknownVtbl inner_table = {inner_QueryInterface, inner_AddRef, inner_Release};
static IDataObjectVtbl data_table = {data_QueryInterface, data_AddRef, data_Release, data_GetData, data_GetDataHere, data_QueryGetData, data_GetCanonicalFormatEtc,
	data_SetData, data_EnumFormatEtc, data_DAdvise, data_DUnadvise, data_EnumDAdvise};
static IPersistStorageVtbl persist_table = {persist_QueryInterface, persist_AddRef, persist_Release, persist_GetClassID, persist_IsDirty, persist_InitNew, persist_Load,
	persist_Save, persist_SaveCompleted, persist_HandsOffStorage};
static IViewObject2Vtbl view_table = {view_QueryInterface, view_AddRef, view_Release, view_Draw, view_GetColorSet, view_Freeze, view_Unfreeze, view_SetAdvise,
	view_GetAdvise, view_GetExtent};
static IOleCache2Vtbl cache_table = {cache_QueryInterface, cache_AddRef, cache_Release, cache_Cache, cache_Uncache, cache_EnumCache, cache_InitCache, cache_SetData,
	cache_UpdateCache, cache_DiscardCache};
static IOleCacheControlVtbl control_table = {control_QueryInterface, control_AddRef, control_Release, control_OnRun, control_OnStop};
static IAdviseSinkVtbl sink_table = {sink_QueryInterface, sink_AddRef, sink_Release, sink_OnDataChange, sink_OnViewChange, sink_OnRename, sink_OnSave, sink_OnClose};

HRESULT WINAPI CreateDataCache(LPUNKNOWN outer, REFCLSID clsid, REFIID iid, LPVOID *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (outer && !IsEqualIID(iid, &IID_IUnknown))
		return E_INVALIDARG;
	data_cache *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->inner.lpVtbl = &inner_table;
	self->data.lpVtbl = &data_table;
	self->persist.lpVtbl = &persist_table;
	self->view.lpVtbl = &view_table;
	self->cache.lpVtbl = &cache_table;
	self->control.lpVtbl = &control_table;
	self->sink.lpVtbl = &sink_table;
	self->refs = 1;
	self->outer = outer ? outer : &self->inner;
	if (clsid)
		self->clsid = *clsid;
	const HRESULT result = IUnknown_QueryInterface(&self->inner, iid, out);
	IUnknown_Release(&self->inner);
	return result;
}
