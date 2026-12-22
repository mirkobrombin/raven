/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the calls a document uses for the objects in it: it makes them from a class, a file, a moniker or data another
 * program offers, loads and saves them, draws them and keeps them running. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"
#include "oleobject.h"

/* What every call that makes an object is asked for. */
typedef struct {
	const IID *iid;
	DWORD render;
	ULONG count; /* formats to keep, each with its flags when there are any */
	DWORD *flags;
	FORMATETC *formats;
	IAdviseSink *sink;
	DWORD *connections;
	IOleClientSite *site;
	IStorage *storage;
	void **out;
} request;

static BOOL valid(const request *wanted)
{
	if (!wanted->out)
		return FALSE;
	*wanted->out = NULL;
	return wanted->iid && wanted->storage && (wanted->render != OLERENDER_FORMAT || (wanted->count && wanted->formats));
}

/* --- Making them. --- */

static BOOL has_program(REFCLSID clsid)
{
	WCHAR key[MAX_PATH], text[MAX_PATH];
	raven_class_key(clsid, L"\\LocalServer32", key);
	return raven_class_value(key, NULL, text, MAX_PATH);
}

/* A library that serves the class makes the object. A class served by a program gets the handler it names, or the system's. A document
 * shows the object of a class nobody registered all the same, when it already has one. */
static HRESULT make_object(REFCLSID clsid, BOOL existing, IUnknown **out)
{
	WCHAR key[MAX_PATH], name[MAX_PATH];
	HRESULT result = CoCreateInstance(clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)out);
	if (SUCCEEDED(result))
		return result;
	raven_class_key(clsid, L"\\InprocHandler32", key);
	if (raven_class_value(key, NULL, name, MAX_PATH) && lstrcmpiW(name, L"ole32.dll") && lstrcmpiW(name, L"ole32") &&
		SUCCEEDED(CoCreateInstance(clsid, NULL, CLSCTX_INPROC_HANDLER, &IID_IUnknown, (void **)out)))
		return S_OK;
	return existing || has_program(clsid) ? OleCreateDefaultHandler(clsid, NULL, &IID_IUnknown, (void **)out) : result;
}

static HRESULT give_storage(IUnknown *object, IStorage *storage, BOOL load)
{
	IPersistStorage *persist;
	HRESULT result = IUnknown_QueryInterface(object, &IID_IPersistStorage, (void **)&persist);
	if (FAILED(result))
		return result;
	result = load ? IPersistStorage_Load(persist, storage) : IPersistStorage_InitNew(persist, storage);
	IPersistStorage_Release(persist);
	return result;
}

/* Gives the object its site before its storage when it says it wants that, else after. */
static HRESULT settle(IUnknown *object, IOleClientSite *site, IStorage *storage, BOOL load)
{
	IOleObject *embedded = NULL;
	DWORD status = 0;
	if (site && SUCCEEDED(IUnknown_QueryInterface(object, &IID_IOleObject, (void **)&embedded)) && FAILED(IOleObject_GetMiscStatus(embedded, DVASPECT_CONTENT, &status)))
		status = 0;
	if (embedded && status & OLEMISC_SETCLIENTSITEFIRST)
		IOleObject_SetClientSite(embedded, site);
	const HRESULT result = give_storage(object, storage, load);
	if (embedded) {
		if (SUCCEEDED(result) && !(status & OLEMISC_SETCLIENTSITEFIRST))
			IOleObject_SetClientSite(embedded, site);
		IOleObject_Release(embedded);
	}
	return result;
}

/* Keeps the pictures that were asked for, which takes a running object to draw them, and tells the caller of its changes. */
static HRESULT keep_pictures(IUnknown *object, const request *wanted)
{
	FORMATETC view = {0, NULL, DVASPECT_CONTENT, -1, (DWORD)-1};
	const BOOL formats = wanted->render == OLERENDER_FORMAT;
	const ULONG count = formats ? wanted->count : 1;
	IOleCache *cache;
	IDataObject *data;
	ULONG index;
	if (wanted->render != OLERENDER_DRAW && !formats)
		return S_OK;
	HRESULT result = OleRun(object);
	if (FAILED(result))
		return result;
	if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IOleCache, (void **)&cache))) {
		for (index = 0; index < count && SUCCEEDED(result); ++index)
			result = IOleCache_Cache(cache, formats || (wanted->count && wanted->formats) ? &wanted->formats[index] : &view,
				ADVF_PRIMEFIRST | (wanted->flags && index < wanted->count ? wanted->flags[index] : 0), NULL);
		IOleCache_Release(cache);
	}
	if (SUCCEEDED(result) && wanted->sink && formats && SUCCEEDED(IUnknown_QueryInterface(object, &IID_IDataObject, (void **)&data))) {
		for (index = 0; index < count; ++index) {
			DWORD connection = 0;
			IDataObject_DAdvise(data, &wanted->formats[index], wanted->flags ? wanted->flags[index] : 0, wanted->sink, &connection);
			if (wanted->connections)
				wanted->connections[index] = connection;
		}
		IDataObject_Release(data);
	}
	return SUCCEEDED(result) ? S_OK : result;
}

/* Hands the object out when all went well, and lets go of it in any case. */
static HRESULT hand_out(IUnknown *object, const request *wanted, HRESULT result)
{
	if (SUCCEEDED(result))
		result = IUnknown_QueryInterface(object, wanted->iid, wanted->out);
	IUnknown_Release(object);
	return result;
}

static HRESULT create(REFCLSID clsid, const request *wanted)
{
	IUnknown *object;
	if (!valid(wanted) || !clsid)
		return E_INVALIDARG;
	HRESULT result = make_object(clsid, FALSE, &object);
	if (FAILED(result))
		return result;
	WriteClassStg(wanted->storage, clsid);
	result = settle(object, wanted->site, wanted->storage, FALSE);
	if (SUCCEEDED(result))
		result = keep_pictures(object, wanted);
	return hand_out(object, wanted, result);
}

static HRESULT load(const request *wanted)
{
	IUnknown *object;
	CLSID clsid, other;
	HRESULT result = ReadClassStg(wanted->storage, &clsid);
	if (FAILED(result))
		return result;
	if (OleGetAutoConvert(&clsid, &other) == S_OK && SUCCEEDED(OleDoAutoConvert(wanted->storage, &other)))
		clsid = other;
	result = make_object(&clsid, TRUE, &object);
	if (FAILED(result))
		return result;
	result = settle(object, wanted->site, wanted->storage, TRUE);
	if (SUCCEEDED(result))
		result = keep_pictures(object, wanted);
	return hand_out(object, wanted, result);
}

/* --- From a file. --- */

static HRESULT data_into(IDataObject *data, const WCHAR *name, IStorage *storage)
{
	FORMATETC format = {(CLIPFORMAT)RegisterClipboardFormatW(name), NULL, DVASPECT_CONTENT, -1, TYMED_ISTORAGE};
	STGMEDIUM medium = {TYMED_ISTORAGE};
	medium.pstg = storage;
	HRESULT result = IDataObject_GetDataHere(data, &format, &medium);
	if (SUCCEEDED(result))
		return result;
	ZeroMemory(&medium, sizeof medium);
	result = IDataObject_GetData(data, &format, &medium);
	if (FAILED(result))
		return result;
	result = medium.tymed == TYMED_ISTORAGE ? IStorage_CopyTo(medium.pstg, 0, NULL, NULL, storage) : DV_E_TYMED;
	ReleaseStgMedium(&medium);
	return result;
}

/* The object of the file saves itself into the storage of the document, which then loads its own. */
static HRESULT create_from_file(LPCOLESTR path, const request *wanted)
{
	IPersistStorage *persist;
	IDataObject *data;
	IMoniker *name;
	IUnknown *source;
	if (!valid(wanted) || !path)
		return E_INVALIDARG;
	HRESULT result = CreateFileMoniker(path, &name);
	if (FAILED(result))
		return result;
	result = BindMoniker(name, 0, &IID_IUnknown, (void **)&source);
	IMoniker_Release(name);
	if (FAILED(result))
		return result;
	result = IUnknown_QueryInterface(source, &IID_IPersistStorage, (void **)&persist);
	if (SUCCEEDED(result)) {
		result = OleSave(persist, wanted->storage, FALSE);
		IPersistStorage_SaveCompleted(persist, NULL);
		IPersistStorage_Release(persist);
	}
	if (FAILED(result) && SUCCEEDED(IUnknown_QueryInterface(source, &IID_IDataObject, (void **)&data))) {
		result = data_into(data, L"Embedded Object", wanted->storage);
		IDataObject_Release(data);
	}
	IUnknown_Release(source);
	return SUCCEEDED(result) ? load(wanted) : result;
}

/* --- Links. --- */

static HRESULT create_link(IMoniker *source, REFCLSID clsid, const request *wanted)
{
	IUnknown *object;
	IOleLink *link;
	if (!valid(wanted) || !source)
		return E_INVALIDARG;
	HRESULT result = make_object(&raven_link_class, TRUE, &object);
	if (FAILED(result))
		return result;
	WriteClassStg(wanted->storage, &raven_link_class);
	result = settle(object, wanted->site, wanted->storage, FALSE);
	if (SUCCEEDED(result))
		result = IUnknown_QueryInterface(object, &IID_IOleLink, (void **)&link);
	if (SUCCEEDED(result)) {
		result = IOleLink_SetSourceMoniker(link, source, clsid);
		IOleLink_Release(link);
	}
	if (SUCCEEDED(result))
		result = keep_pictures(object, wanted);
	return hand_out(object, wanted, result);
}

static HRESULT create_link_to_file(LPCOLESTR path, const request *wanted)
{
	IMoniker *source;
	CLSID clsid;
	if (!valid(wanted) || !path)
		return E_INVALIDARG;
	HRESULT result = CreateFileMoniker(path, &source);
	if (FAILED(result))
		return result;
	result = create_link(source, SUCCEEDED(GetClassFile(path, &clsid)) ? &clsid : NULL, wanted);
	IMoniker_Release(source);
	return result;
}

/* --- From what another program offers. --- */

static BOOL offers(IDataObject *data, const WCHAR *const *names, ULONG count)
{
	CLIPFORMAT formats[8];
	IEnumFORMATETC *list;
	FORMATETC format;
	ULONG index;
	BOOL found = FALSE;
	for (index = 0; index < count; ++index)
		formats[index] = (CLIPFORMAT)RegisterClipboardFormatW(names[index]);
	if (FAILED(IDataObject_EnumFormatEtc(data, DATADIR_GET, &list)) || !list)
		return FALSE;
	while (!found && IEnumFORMATETC_Next(list, 1, &format, NULL) == S_OK) {
		for (index = 0; index < count && !found; ++index)
			found = format.cfFormat == formats[index];
		CoTaskMemFree(format.ptd);
	}
	IEnumFORMATETC_Release(list);
	return found;
}

static const WCHAR *const embedded_names[] = {L"Embedded Object", L"Embed Source"};
static const WCHAR *const file_names[] = {L"FileNameW", L"FileName"};
static const WCHAR *const link_names[] = {L"Link Source"};
static const CLIPFORMAT picture_formats[] = {CF_ENHMETAFILE, CF_METAFILEPICT, CF_DIB, CF_BITMAP};

/* The first picture the data has, as a format to ask for. */
static BOOL offers_picture(IDataObject *data, FORMATETC *format)
{
	ULONG index;
	for (index = 0; index < ARRAYSIZE(picture_formats); ++index) {
		const FORMATETC picture = {picture_formats[index], NULL, DVASPECT_CONTENT, -1, raven_picture_medium(picture_formats[index])};
		*format = picture;
		if (IDataObject_QueryGetData(data, format) == S_OK)
			return TRUE;
	}
	return FALSE;
}

HRESULT WINAPI OleQueryCreateFromData(LPDATAOBJECT data)
{
	FORMATETC format;
	if (!data)
		return E_INVALIDARG;
	if (offers(data, embedded_names, ARRAYSIZE(embedded_names)) || offers(data, file_names, ARRAYSIZE(file_names)))
		return S_OK;
	return offers_picture(data, &format) ? OLE_S_STATIC : S_FALSE;
}

HRESULT WINAPI OleQueryLinkFromData(LPDATAOBJECT data)
{
	if (!data)
		return E_INVALIDARG;
	return offers(data, link_names, ARRAYSIZE(link_names)) || offers(data, file_names, ARRAYSIZE(file_names)) ? S_OK : S_FALSE;
}

static BOOL offered_file(IDataObject *data, WCHAR *path)
{
	int index;
	path[0] = 0;
	for (index = 0; index < 2 && !path[0]; ++index) {
		FORMATETC format = {(CLIPFORMAT)RegisterClipboardFormatW(file_names[index]), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
		STGMEDIUM medium = {0};
		if (FAILED(IDataObject_GetData(data, &format, &medium)))
			continue;
		const void *text = medium.tymed == TYMED_HGLOBAL ? GlobalLock(medium.hGlobal) : NULL;
		if (text) {
			if (index)
				MultiByteToWideChar(CP_ACP, 0, text, -1, path, MAX_PATH);
			else
				lstrcpynW(path, text, MAX_PATH);
			GlobalUnlock(medium.hGlobal);
		}
		ReleaseStgMedium(&medium);
	}
	return path[0] != 0;
}

/* The class the data says it is of, for a storage that does not say. */
static void name_class(IDataObject *data, IStorage *storage)
{
	FORMATETC format = {(CLIPFORMAT)RegisterClipboardFormatW(L"Object Descriptor"), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
	STGMEDIUM medium = {0};
	CLSID clsid;
	if ((SUCCEEDED(ReadClassStg(storage, &clsid)) && !IsEqualCLSID(&clsid, &CLSID_NULL)) || FAILED(IDataObject_GetData(data, &format, &medium)))
		return;
	const OBJECTDESCRIPTOR *about = medium.tymed == TYMED_HGLOBAL ? GlobalLock(medium.hGlobal) : NULL;
	if (about) {
		WriteClassStg(storage, &about->clsid);
		GlobalUnlock(medium.hGlobal);
	}
	ReleaseStgMedium(&medium);
}

static HRESULT create_from_data(IDataObject *data, const request *wanted)
{
	WCHAR path[MAX_PATH];
	ULONG index;
	if (!valid(wanted) || !data)
		return E_INVALIDARG;
	for (index = 0; index < ARRAYSIZE(embedded_names); ++index)
		if (offers(data, &embedded_names[index], 1) && SUCCEEDED(data_into(data, embedded_names[index], wanted->storage))) {
			name_class(data, wanted->storage);
			return load(wanted);
		}
	return offered_file(data, path) ? create_from_file(path, wanted) : DV_E_FORMATETC;
}

/* The source of the link is a moniker in a stream, with its class after it. */
static HRESULT create_link_from_data(IDataObject *data, const request *wanted)
{
	FORMATETC format = {(CLIPFORMAT)RegisterClipboardFormatW(link_names[0]), NULL, DVASPECT_CONTENT, -1, TYMED_ISTREAM};
	const LARGE_INTEGER start = {{0}};
	STGMEDIUM medium = {0};
	WCHAR path[MAX_PATH];
	IMoniker *source;
	CLSID clsid;
	if (!valid(wanted) || !data)
		return E_INVALIDARG;
	HRESULT result = IDataObject_GetData(data, &format, &medium);
	if (FAILED(result))
		return offered_file(data, path) ? create_link_to_file(path, wanted) : result;
	if (medium.tymed != TYMED_ISTREAM) {
		ReleaseStgMedium(&medium);
		return DV_E_TYMED;
	}
	IStream_Seek(medium.pstm, start, STREAM_SEEK_SET, NULL);
	result = OleLoadFromStream(medium.pstm, &IID_IMoniker, (void **)&source);
	if (SUCCEEDED(result)) {
		result = create_link(source, SUCCEEDED(ReadClassStm(medium.pstm, &clsid)) ? &clsid : NULL, wanted);
		IMoniker_Release(source);
	}
	ReleaseStgMedium(&medium);
	return result;
}

/* --- Pictures without a program. --- */

HRESULT WINAPI OleCreateStaticFromData(LPDATAOBJECT data, REFIID iid, DWORD render, LPFORMATETC format, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = {iid, OLERENDER_NONE, 0, NULL, NULL, NULL, NULL, site, storage, out};
	FORMATETC picture;
	STGMEDIUM medium = {0};
	IUnknown *object;
	IOleCache *cache;
	LPOLESTR type;
	if (!valid(&wanted) || !data)
		return E_INVALIDARG;
	if (render == OLERENDER_FORMAT && format)
		picture = *format;
	else if (!offers_picture(data, &picture))
		return DV_E_FORMATETC;
	if (!raven_picture_medium(picture.cfFormat))
		return DV_E_CLIPFORMAT;
	const CLSID *clsid = raven_class_of_static(picture.cfFormat == CF_ENHMETAFILE ? STATIC_ENHANCED : picture.cfFormat == CF_METAFILEPICT ? STATIC_METAFILE : STATIC_DIB);
	HRESULT result = IDataObject_GetData(data, &picture, &medium);
	if (FAILED(result))
		return result;
	result = OleCreateDefaultHandler(clsid, NULL, &IID_IUnknown, (void **)&object);
	if (FAILED(result)) {
		ReleaseStgMedium(&medium);
		return result;
	}
	WriteClassStg(storage, clsid);
	result = settle(object, site, storage, FALSE);
	if (SUCCEEDED(result))
		result = IUnknown_QueryInterface(object, &IID_IOleCache, (void **)&cache);
	if (SUCCEEDED(result)) {
		result = IOleCache_Cache(cache, &picture, 0, NULL);
		if (SUCCEEDED(result))
			result = IOleCache_SetData(cache, &picture, &medium, FALSE);
		IOleCache_Release(cache);
	}
	ReleaseStgMedium(&medium);
	IOleObject *embedded;
	if (SUCCEEDED(result) && SUCCEEDED(IUnknown_QueryInterface(object, &IID_IOleObject, (void **)&embedded))) {
		if (SUCCEEDED(IOleObject_GetUserType(embedded, USERCLASSTYPE_FULL, &type))) {
			WriteFmtUserTypeStg(storage, picture.cfFormat, type);
			CoTaskMemFree(type);
		}
		IOleObject_Release(embedded);
	}
	return hand_out(object, &wanted, result);
}

/* --- The calls, each with one format or with many. --- */

#define ONE_FORMAT {iid, render, format ? 1 : 0, NULL, format, NULL, NULL, site, storage, out}
#define MANY_FORMATS {iid, render, count, flags, formats, sink, connections, site, storage, out}

HRESULT WINAPI OleCreate(REFCLSID clsid, REFIID iid, DWORD render, LPFORMATETC format, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = ONE_FORMAT;
	return create(clsid, &wanted);
}

HRESULT WINAPI OleCreateEx(REFCLSID clsid, REFIID iid, DWORD options, DWORD render, ULONG count, DWORD *flags, LPFORMATETC formats, IAdviseSink *sink,
	DWORD *connections, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = MANY_FORMATS;
	return create(clsid, &wanted);
}

HRESULT WINAPI OleCreateFromFile(REFCLSID clsid, LPCOLESTR path, REFIID iid, DWORD render, LPFORMATETC format, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = ONE_FORMAT;
	return create_from_file(path, &wanted);
}

HRESULT WINAPI OleCreateFromFileEx(REFCLSID clsid, LPCOLESTR path, REFIID iid, DWORD options, DWORD render, ULONG count, DWORD *flags, LPFORMATETC formats,
	IAdviseSink *sink, DWORD *connections, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = MANY_FORMATS;
	return create_from_file(path, &wanted);
}

HRESULT WINAPI OleCreateFromData(LPDATAOBJECT data, REFIID iid, DWORD render, LPFORMATETC format, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = ONE_FORMAT;
	return create_from_data(data, &wanted);
}

HRESULT WINAPI OleCreateFromDataEx(LPDATAOBJECT data, REFIID iid, DWORD options, DWORD render, ULONG count, DWORD *flags, LPFORMATETC formats, IAdviseSink *sink,
	DWORD *connections, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = MANY_FORMATS;
	return create_from_data(data, &wanted);
}

HRESULT WINAPI OleCreateLink(LPMONIKER source, REFIID iid, DWORD render, LPFORMATETC format, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = ONE_FORMAT;
	return create_link(source, NULL, &wanted);
}

HRESULT WINAPI OleCreateLinkEx(LPMONIKER source, REFIID iid, DWORD options, DWORD render, ULONG count, DWORD *flags, LPFORMATETC formats, IAdviseSink *sink,
	DWORD *connections, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = MANY_FORMATS;
	return create_link(source, NULL, &wanted);
}

HRESULT WINAPI OleCreateLinkToFile(LPCOLESTR path, REFIID iid, DWORD render, LPFORMATETC format, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = ONE_FORMAT;
	return create_link_to_file(path, &wanted);
}

HRESULT WINAPI OleCreateLinkToFileEx(LPCOLESTR path, REFIID iid, DWORD options, DWORD render, ULONG count, DWORD *flags, LPFORMATETC formats, IAdviseSink *sink,
	DWORD *connections, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = MANY_FORMATS;
	return create_link_to_file(path, &wanted);
}

HRESULT WINAPI OleCreateLinkFromData(LPDATAOBJECT data, REFIID iid, DWORD render, LPFORMATETC format, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = ONE_FORMAT;
	return create_link_from_data(data, &wanted);
}

HRESULT WINAPI OleCreateLinkFromDataEx(LPDATAOBJECT data, REFIID iid, DWORD options, DWORD render, ULONG count, DWORD *flags, LPFORMATETC formats,
	IAdviseSink *sink, DWORD *connections, LPOLECLIENTSITE site, LPSTORAGE storage, LPVOID *out)
{
	const request wanted = MANY_FORMATS;
	return create_link_from_data(data, &wanted);
}

HRESULT WINAPI OleLoad(LPSTORAGE storage, REFIID iid, LPOLECLIENTSITE site, LPVOID *out)
{
	const request wanted = {iid, OLERENDER_NONE, 0, NULL, NULL, NULL, NULL, site, storage, out};
	return valid(&wanted) ? load(&wanted) : E_INVALIDARG;
}

HRESULT WINAPI OleSave(LPPERSISTSTORAGE object, LPSTORAGE storage, WINBOOL same)
{
	CLSID clsid;
	if (!object || !storage)
		return E_INVALIDARG;
	HRESULT result = IPersistStorage_GetClassID(object, &clsid);
	if (SUCCEEDED(result))
		result = WriteClassStg(storage, &clsid);
	if (SUCCEEDED(result))
		result = IPersistStorage_Save(object, storage, same);
	return SUCCEEDED(result) ? IStorage_Commit(storage, STGC_DEFAULT) : result;
}

HRESULT WINAPI OleDraw(LPUNKNOWN object, DWORD aspect, HDC dc, LPCRECT bounds)
{
	IViewObject *view;
	if (!object || !bounds)
		return E_INVALIDARG;
	const RECTL area = {bounds->left, bounds->top, bounds->right, bounds->bottom};
	HRESULT result = IUnknown_QueryInterface(object, &IID_IViewObject, (void **)&view);
	if (FAILED(result))
		return DV_E_NOIVIEWOBJECT;
	result = IViewObject_Draw(view, aspect, -1, NULL, NULL, NULL, dc, &area, NULL, NULL, 0);
	IViewObject_Release(view);
	return result;
}

/* --- Running. --- */

/* An object without the interface has no state apart from running. */
static IRunnableObject *runnable_of(IUnknown *object)
{
	IRunnableObject *runnable;
	return SUCCEEDED(IUnknown_QueryInterface(object, &IID_IRunnableObject, (void **)&runnable)) ? runnable : NULL;
}

WINBOOL WINAPI OleIsRunning(LPOLEOBJECT object)
{
	IRunnableObject *runnable = object ? runnable_of((IUnknown *)object) : NULL;
	if (!runnable)
		return object != NULL;
	const BOOL running = IRunnableObject_IsRunning(runnable);
	IRunnableObject_Release(runnable);
	return running;
}

HRESULT WINAPI OleLockRunning(LPUNKNOWN object, WINBOOL lock, WINBOOL last_closes)
{
	if (!object)
		return E_INVALIDARG;
	IRunnableObject *runnable = runnable_of(object);
	if (!runnable)
		return CoLockObjectExternal(object, lock, last_closes);
	const HRESULT result = IRunnableObject_LockRunning(runnable, lock, last_closes);
	IRunnableObject_Release(runnable);
	return result;
}

HRESULT WINAPI OleSetContainedObject(LPUNKNOWN object, WINBOOL contained)
{
	if (!object)
		return E_INVALIDARG;
	IRunnableObject *runnable = runnable_of(object);
	if (!runnable)
		return S_OK;
	const HRESULT result = IRunnableObject_SetContainedObject(runnable, contained);
	IRunnableObject_Release(runnable);
	return result;
}

HRESULT WINAPI OleNoteObjectVisible(LPUNKNOWN object, WINBOOL visible)
{
	return object ? CoLockObjectExternal(object, visible, TRUE) : E_INVALIDARG;
}

/* --- An object loaded with its interfaces in one call. --- */

static HRESULT query_all(IUnknown *object, DWORD count, MULTI_QI *results)
{
	DWORD index, found = 0;
	for (index = 0; index < count; ++index) {
		results[index].hr = IUnknown_QueryInterface(object, results[index].pIID, (void **)&results[index].pItf);
		found += SUCCEEDED(results[index].hr);
	}
	IUnknown_Release(object);
	return found == count ? S_OK : found ? CO_S_NOTALLINTERFACES : E_NOINTERFACE;
}

HRESULT WINAPI CoGetInstanceFromFile(COSERVERINFO *machine, CLSID *clsid, IUnknown *outer, DWORD context, DWORD mode, OLECHAR *path, DWORD count, MULTI_QI *results)
{
	IPersistFile *file;
	CLSID found;
	if (!path || !count || !results)
		return E_INVALIDARG;
	HRESULT result = clsid ? S_OK : GetClassFile(path, &found);
	if (SUCCEEDED(result))
		result = CoCreateInstance(clsid ? clsid : &found, outer, context, &IID_IPersistFile, (void **)&file);
	if (FAILED(result))
		return result;
	result = IPersistFile_Load(file, path, mode);
	if (SUCCEEDED(result))
		return query_all((IUnknown *)file, count, results);
	IPersistFile_Release(file);
	return result;
}

HRESULT WINAPI CoGetInstanceFromIStorage(COSERVERINFO *machine, CLSID *clsid, IUnknown *outer, DWORD context, IStorage *storage, DWORD count, MULTI_QI *results)
{
	IPersistStorage *persist;
	CLSID found;
	if (!storage || !count || !results)
		return E_INVALIDARG;
	HRESULT result = clsid ? S_OK : ReadClassStg(storage, &found);
	if (SUCCEEDED(result))
		result = CoCreateInstance(clsid ? clsid : &found, outer, context, &IID_IPersistStorage, (void **)&persist);
	if (FAILED(result))
		return result;
	result = IPersistStorage_Load(persist, storage);
	if (SUCCEEDED(result))
		return query_all((IUnknown *)persist, count, results);
	IPersistStorage_Release(persist);
	return result;
}
