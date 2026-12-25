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

/* Tells the page's onerror, then the program that shows the page. */
static HRESULT WINAPI site_OnScriptError(IActiveScriptSite *face, IActiveScriptError *error)
{
	document *const page = of(face)->page;
	EXCEPINFO info = {0};
	DWORD context = 0;
	ULONG line = 0;
	LONG column = 0;
	VARIANT handler, args[3], answer;
	WCHAR text[600];
	if (!page || FAILED(IActiveScriptError_GetExceptionInfo(error, &info)))
		return S_OK;
	IActiveScriptError_GetSourcePosition(error, &context, &line, &column);
	event_get(&page->view->base, L"onerror", &handler);
	VariantInit(&answer);
	if (dispatch_of(&handler)) {
		give_text(args, info.bstrDescription);
		give_text(args + 1, page->address);
		give_number(args + 2, (LONG)line + 1);
		call_function(dispatch_of(&handler), object_dispatch(&page->view->base), args, 3, &answer);
		VariantClear(args);
		VariantClear(args + 1);
	}
	if (!flag_of(&answer)) {
		IOleCommandTarget *program = NULL;
		if (page->host_ui && SUCCEEDED(IDocHostUIHandler_QueryInterface(page->host_ui, &IID_IOleCommandTarget, (void **)&program))) {
			blank_event(page->view, args);
			IOleCommandTarget_Exec(program, &CGID_DocHostCommandHandler, OLECMDID_SHOWSCRIPTERROR, OLECMDEXECOPT_DODEFAULT, args, args + 1);
			VariantClear(args);
			IOleCommandTarget_Release(program);
		}
		wnsprintfW(text, ARRAYSIZE(text), L"mshtml: %s(%lu): %s\n", page->address ? page->address : L"", line + 1, info.bstrDescription ? info.bstrDescription : L"");
		OutputDebugStringW(text);
	}
	VariantClear(&answer);
	VariantClear(&handler);
	SysFreeString(info.bstrSource);
	SysFreeString(info.bstrDescription);
	SysFreeString(info.bstrHelpFile);
	return S_OK;
}

static HRESULT WINAPI site_OnEnterScript(IActiveScriptSite *face)
{
	if (of(face)->page)
		++of(face)->page->running;
	return S_OK;
}

static HRESULT WINAPI site_OnLeaveScript(IActiveScriptSite *face)
{
	if (of(face)->page)
		--of(face)->page->running;
	return S_OK;
}

static IActiveScriptSiteVtbl site_methods = {site_QueryInterface, site_AddRef, site_Release, site_GetLCID, site_GetItemInfo, site_GetDocVersionString,
	site_OnScriptTerminate, site_OnStateChange, site_OnScriptError, site_OnEnterScript, site_OnLeaveScript};

static script_site *of_place(IActiveScriptSiteWindow *face) { return CONTAINING_RECORD(face, script_site, place); }

static HRESULT WINAPI place_QueryInterface(IActiveScriptSiteWindow *face, REFIID riid, void **out)
{
	return site_QueryInterface(&of_place(face)->site, riid, out);
}

static ULONG WINAPI place_AddRef(IActiveScriptSiteWindow *face) { return site_AddRef(&of_place(face)->site); }
static ULONG WINAPI place_Release(IActiveScriptSiteWindow *face) { return site_Release(&of_place(face)->site); }

static HRESULT WINAPI place_GetWindow(IActiveScriptSiteWindow *face, HWND *out)
{
	*out = of_place(face)->page ? of_place(face)->page->window : NULL;
	return S_OK;
}

static HRESULT WINAPI place_EnableModeless(IActiveScriptSiteWindow *face, BOOL enable) { return S_OK; }

static IActiveScriptSiteWindowVtbl place_methods = {place_QueryInterface, place_AddRef, place_Release, place_GetWindow, place_EnableModeless};

static script_site *of_services(IServiceProvider *face) { return CONTAINING_RECORD(face, script_site, services); }

static HRESULT WINAPI services_QueryInterface(IServiceProvider *face, REFIID riid, void **out)
{
	return site_QueryInterface(&of_services(face)->site, riid, out);
}

static ULONG WINAPI services_AddRef(IServiceProvider *face) { return site_AddRef(&of_services(face)->site); }
static ULONG WINAPI services_Release(IServiceProvider *face) { return site_Release(&of_services(face)->site); }
