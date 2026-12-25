/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the scripts of a page. Each language has one engine, which finds the window's members among its own names; what the
 * scripts define is found again as members of the window, whatever language asks. */
#include "page.h"
#include <objsafe.h>

typedef struct script_site {
	IActiveScriptSite site;
	IActiveScriptSiteWindow place;
	IServiceProvider services;
	LONG references;
	/* NULL when the page let the engine go. */
	document *page;
} script_site;

static script_site *of(IActiveScriptSite *face) { return CONTAINING_RECORD(face, script_site, site); }

static HRESULT WINAPI site_QueryInterface(IActiveScriptSite *face, REFIID riid, void **out)
{
	script_site *const self = of(face);
	*out = NULL;
	if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IActiveScriptSite))
		*out = &self->site;
	else if (IsEqualGUID(riid, &IID_IActiveScriptSiteWindow))
		*out = &self->place;
	else if (IsEqualGUID(riid, &IID_IServiceProvider))
		*out = &self->services;
	if (!*out)
		return E_NOINTERFACE;
	IActiveScriptSite_AddRef(face);
	return S_OK;
}

static ULONG WINAPI site_AddRef(IActiveScriptSite *face) { return InterlockedIncrement(&of(face)->references); }

static ULONG WINAPI site_Release(IActiveScriptSite *face)
{
	const ULONG left = InterlockedDecrement(&of(face)->references);
	if (!left)
		release_memory(of(face));
	return left;
}

static HRESULT WINAPI site_GetLCID(IActiveScriptSite *face, LCID *out)
{
	*out = GetUserDefaultLCID();
	return S_OK;
}

static HRESULT WINAPI site_GetItemInfo(IActiveScriptSite *face, LPCOLESTR name, DWORD wanted, IUnknown **item, ITypeInfo **info)
{
	const script_site *const self = of(face);
	if (info && wanted & SCRIPTINFO_ITYPEINFO)
		*info = NULL;
	if (!(wanted & SCRIPTINFO_IUNKNOWN))
		return S_OK;
	*item = NULL;
	if (!self->page || lstrcmpiW(name, L"window"))
		return TYPE_E_ELEMENTNOTFOUND;
	object_add(&self->page->view->base);
	*item = (IUnknown *)object_dispatch(&self->page->view->base);
	return S_OK;
}

static HRESULT WINAPI site_GetDocVersionString(IActiveScriptSite *face, BSTR *out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI site_OnScriptTerminate(IActiveScriptSite *face, const VARIANT *result, const EXCEPINFO *info) { return S_OK; }
static HRESULT WINAPI site_OnStateChange(IActiveScriptSite *face, SCRIPTSTATE state) { return S_OK; }
