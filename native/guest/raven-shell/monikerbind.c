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
