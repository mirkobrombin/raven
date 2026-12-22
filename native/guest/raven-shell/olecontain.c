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
