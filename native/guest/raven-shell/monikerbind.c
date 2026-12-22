/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the system's monikers lead to, how names become monikers, and their form in a stream, which is the one the
 * documents of Office keep links in. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <shlwapi.h>

#include "classes.h"
#include "moniker.h"

static BIND_OPTS2 options_of(IBindCtx *context)
{
	BIND_OPTS2 options = {sizeof options};
	options.grfMode = STGM_READWRITE;
	options.dwClassContext = CLSCTX_SERVER;
	IBindCtx_GetBindOptions(context, (BIND_OPTS *)&options);
	return options;
}

/* The object the running object table has under a moniker, or nothing. */
static IUnknown *running_object(IBindCtx *context, IMoniker *name)
{
	IRunningObjectTable *table;
	IUnknown *object = NULL;
	if (!name || FAILED(context ? IBindCtx_GetRunningObjectTable(context, &table) : GetRunningObjectTable(0, &table)))
		return NULL;
	if (IRunningObjectTable_GetObject(table, name, &object) != S_OK)
		object = NULL;
	IRunningObjectTable_Release(table);
	return object;
}

static HRESULT give(IUnknown *object, IBindCtx *context, REFIID iid, void **out)
{
	const HRESULT result = IUnknown_QueryInterface(object, iid, out);
	if (SUCCEEDED(result))
		IBindCtx_RegisterObjectBound(context, object);
	IUnknown_Release(object);
	return result;
}

/* The moniker with what stands to its left. */
static HRESULT joined(moniker *self, IMoniker *left, IMoniker **out)
{
	return CreateGenericComposite(left, &self->iface, out);
}

static IUnknown *running_with(moniker *self, IBindCtx *context, IMoniker *left)
{
	IMoniker *whole;
	if (FAILED(joined(self, left, &whole)))
		return NULL;
	IUnknown *object = running_object(context, whole);
	if (whole)
		IMoniker_Release(whole);
	return object;
}

/* The last part of a composite and all that comes before it, with what stands to the left of the whole. */
static HRESULT split(moniker *self, IMoniker *left, IMoniker **before, IMoniker **last)
{
	IMoniker *own;
	HRESULT result = raven_compose(self->parts, self->count - 1, &own);
	if (FAILED(result))
		return result;
	result = CreateGenericComposite(left, own, before);
	if (own)
		IMoniker_Release(own);
	*last = self->parts[self->count - 1];
	return result;
}

/* An object of the class a file belongs to reads the file itself, or the storage it is. */
static HRESULT open_file(moniker *self, IBindCtx *context, REFIID iid, void **out)
{
	const BIND_OPTS2 options = options_of(context);
	IPersistFile *file;
	IPersistStorage *stored;
	IStorage *storage;
	CLSID clsid;
	HRESULT result = GetClassFile(self->text, &clsid);
	if (FAILED(result))
		return GetFileAttributesW(self->text) == INVALID_FILE_ATTRIBUTES ? MK_E_CANTOPENFILE : result;
	result = CoCreateInstance(&clsid, NULL, options.dwClassContext, &IID_IPersistFile, (void **)&file);
	if (SUCCEEDED(result)) {
		result = IPersistFile_Load(file, self->text, options.grfMode);
		if (SUCCEEDED(result))
			return give((IUnknown *)file, context, iid, out);
		IPersistFile_Release(file);
		return result;
	}
	if (result != E_NOINTERFACE || FAILED(CoCreateInstance(&clsid, NULL, options.dwClassContext, &IID_IPersistStorage, (void **)&stored)))
		return result;
	result = StgOpenStorage(self->text, NULL, options.grfMode | STGM_SHARE_EXCLUSIVE, NULL, 0, &storage);
	if (SUCCEEDED(result)) {
		result = IPersistStorage_Load(stored, storage);
		IStorage_Release(storage);
	}
	if (SUCCEEDED(result))
		return give((IUnknown *)stored, context, iid, out);
	IPersistStorage_Release(stored);
	return result;
}

/* A file after another moniker is opened by the class that one leads to. */
static HRESULT open_file_with(moniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	const BIND_OPTS2 options = options_of(context);
	IClassFactory *factory;
	IPersistFile *file;
	HRESULT result = IMoniker_BindToObject(left, context, NULL, &IID_IClassFactory, (void **)&factory);
	if (FAILED(result))
		return result;
	result = IClassFactory_CreateInstance(factory, NULL, &IID_IPersistFile, (void **)&file);
	IClassFactory_Release(factory);
	if (FAILED(result))
		return result;
	result = IPersistFile_Load(file, self->text, options.grfMode);
	if (SUCCEEDED(result))
		return give((IUnknown *)file, context, iid, out);
	IPersistFile_Release(file);
	return result;
}

/* How long an item's container may take, from the deadline of the binding. */
static DWORD speed_of(IBindCtx *context)
{
	const BIND_OPTS2 options = options_of(context);
	if (!options.dwTickCountDeadline)
		return BINDSPEED_INDEFINITE;
	return options.dwTickCountDeadline > 2500 ? BINDSPEED_MODERATE : BINDSPEED_IMMEDIATE;
}

static HRESULT container_of(IBindCtx *context, IMoniker *left, IOleItemContainer **out)
{
	return left ? IMoniker_BindToObject(left, context, NULL, &IID_IOleItemContainer, (void **)out) : E_INVALIDARG;
}

static HRESULT class_object(moniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	const BIND_OPTS2 options = options_of(context);
	IClassActivator *activator;
	if (!left)
		return CoGetClassObject(&self->clsid, options.dwClassContext, NULL, iid, out);
	HRESULT result = IMoniker_BindToObject(left, context, NULL, &IID_IClassActivator, (void **)&activator);
	if (FAILED(result))
		return result;
	result = IClassActivator_GetClassObject(activator, &self->clsid, options.dwClassContext, options.locale, iid, out);
	IClassActivator_Release(activator);
	return result;
}
