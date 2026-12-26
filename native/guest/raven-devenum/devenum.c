/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven devenum component: the filters and devices of a category, as devenum.dll lists them. */
#include "../raven-quartz/classes.h"
#include "../raven-quartz/devices.h"
#include <ole2.h>

/* ---- one object for the list and for names ---- */

typedef struct {
	ICreateDevEnum face;
	IParseDisplayName names;
	LONG references;
} lister;

static ULONG reference_lister(lister *self) { return InterlockedIncrement(&self->references); }

static ULONG release_lister(lister *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left)
		LocalFree(self);
	return left;
}

static HRESULT query_lister(lister *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_ICreateDevEnum) ? (void *)&self->face : same(iid, &IID_IParseDisplayName) ? (void *)&self->names : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference_lister(self);
	return S_OK;
}

FACE_OF(lister, ICreateDevEnum, face, query_lister, reference_lister, release_lister)
FACE_OF(lister, IParseDisplayName, names, query_lister, reference_lister, release_lister)

/* An empty category has no list at all. */
static HRESULT WINAPI face_list(ICreateDevEnum *self, REFCLSID category, IEnumMoniker **out, DWORD flags)
{
	IMoniker **found;
	ULONG count;
	HRESULT status;
	(void)self, (void)flags;
	if (!category || !out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = gather(category, &found, &count)))
		return status;
	if (count)
		return list_monikers(found, count, out);
	LocalFree(found);
	return S_FALSE;
}

static HRESULT WINAPI names_parse(IParseDisplayName *self, IBindCtx *context, LPOLESTR text, ULONG *used, IMoniker **out)
{
	HRESULT status;
	(void)self, (void)context;
	if (!text || !used || !out)
		return E_POINTER;
	status = parse_moniker(text, out);
	*used = SUCCEEDED(status) ? lstrlenW(text) : 0;
	return status;
}

static ICreateDevEnumVtbl face_table = {face_query, face_reference, face_release, face_list};
static IParseDisplayNameVtbl names_table = {names_query, names_reference, names_release, names_parse};

static HRESULT new_lister(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	lister *const made = LocalAlloc(LPTR, sizeof *made);
	HRESULT status;
	(void)identity, (void)outer;
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	made->names.lpVtbl = &names_table;
	made->references = 1;
	status = query_lister(made, iid, out);
	release_lister(made);
	return status;
}

/* ---- exports ---- */

static const class_entry classes[] = {{&CLSID_SystemDeviceEnum, new_lister, STANDS_ALONE}, {&CLSID_CDeviceMoniker, new_lister, STANDS_ALONE}};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID identity, REFIID iid, void **out) { return give_class(classes, ARRAYSIZE(classes), identity, iid, out); }
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
EXPORT HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
EXPORT HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
