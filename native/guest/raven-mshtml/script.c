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

static HRESULT WINAPI services_QueryService(IServiceProvider *face, REFGUID service, REFIID riid, void **out)
{
	document *const page = of_services(face)->page;
	*out = NULL;
	if (!page)
		return E_UNEXPECTED;
	if (IsEqualGUID(service, &IID_IInternetHostSecurityManager))
		return host_manager_create(page, riid, out);
	return site_service(page, service, riid, out);
}

static IServiceProviderVtbl services_methods = {services_QueryInterface, services_AddRef, services_Release, services_QueryService};

/* ---- engines ---- */

/* The engine for a language of the markup: NULL for what is no script at all. */
static const WCHAR *engine_of(const WCHAR *language)
{
	if (!language || !*language)
		return L"JScript";
	if (!StrCmpNIW(language, L"text/", 5))
		language += 5;
	else if (!StrCmpNIW(language, L"application/", 12))
		language += 12;
	if (!StrCmpNIW(language, L"x-", 2))
		language += 2;
	if (!StrCmpNIW(language, L"javascript", 10) || !StrCmpNIW(language, L"jscript", 7) || !StrCmpNIW(language, L"ecmascript", 10) ||
		!StrCmpNIW(language, L"livescript", 10))
		return L"JScript";
	return !StrCmpNIW(language, L"vbs", 3) ? L"VBScript" : NULL;
}

static script_engine *find_engine(document *page, const WCHAR *language, BOOL make)
{
	const WCHAR *const name = engine_of(language);
	script_engine *one;
	script_site *site;
	IObjectSafety *safety;
	CLSID clsid;
	if (!name)
		return NULL;
	for (one = page->engines; one; one = one->next)
		if (!lstrcmpW(one->language, name))
			return one;
	if (!make || page->closing || FAILED(CLSIDFromProgID(name, &clsid)) || !(one = allocate(sizeof *one)))
		return NULL;
	if (!(site = allocate(sizeof *site))) {
		release_memory(one);
		return NULL;
	}
	site->site.lpVtbl = &site_methods;
	site->place.lpVtbl = &place_methods;
	site->services.lpVtbl = &services_methods;
	site->references = 1;
	site->page = page;
	if (FAILED(CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IActiveScript, (void **)&one->engine)) ||
		FAILED(IActiveScript_QueryInterface(one->engine, &IID_IActiveScriptParse, (void **)&one->parser)) ||
		FAILED(IActiveScript_SetScriptSite(one->engine, &site->site)) || FAILED(one->parser->lpVtbl->InitNew(one->parser)) ||
		FAILED(IActiveScript_AddNamedItem(one->engine, L"window", SCRIPTITEM_ISVISIBLE | SCRIPTITEM_ISSOURCE | SCRIPTITEM_GLOBALMEMBERS)) ||
		FAILED(IActiveScript_SetScriptState(one->engine, SCRIPTSTATE_CONNECTED))) {
		if (one->parser)
			one->parser->lpVtbl->Release(one->parser);
		if (one->engine)
			IActiveScript_Release(one->engine);
		IActiveScriptSite_Release(&site->site);
		release_memory(one);
		return NULL;
	}
	/* The engine asks this site before it makes objects for a script. */
	if (SUCCEEDED(IActiveScript_QueryInterface(one->engine, &IID_IObjectSafety, (void **)&safety))) {
		IObjectSafety_SetInterfaceSafetyOptions(safety, &IID_IDispatch, INTERFACE_USES_SECURITY_MANAGER | INTERFACE_USES_DISPEX,
			INTERFACE_USES_SECURITY_MANAGER | INTERFACE_USES_DISPEX);
		IObjectSafety_Release(safety);
	}
	one->language = copy_text(name);
	one->visual = !lstrcmpW(name, L"VBScript");
	one->site = site;
	one->next = page->engines;
	return page->engines = one;
}

void close_scripts(document *page)
{
	while (page->engines) {
		script_engine *const one = page->engines;
		page->engines = one->next;
		one->site->page = NULL;
		IActiveScript_Close(one->engine);
		one->parser->lpVtbl->Release(one->parser);
		IActiveScript_Release(one->engine);
		IActiveScriptSite_Release(&one->site->site);
		release_memory(one->language);
		release_memory(one);
	}
	page->running = 0;
}

BOOL run_script(document *page, const WCHAR *language, const WCHAR *text, ULONG line)
{
	script_engine *const one = find_engine(page, language, TRUE);
	EXCEPINFO info = {0};
	VARIANT ignored;
	VariantInit(&ignored);
	return one && SUCCEEDED(one->parser->lpVtbl->ParseScriptText(one->parser, text, L"window", NULL, L"</SCRIPT>", 0, line,
		SCRIPTTEXT_ISVISIBLE | SCRIPTTEXT_HOSTMANAGESSOURCE, &ignored, &info));
}

HRESULT evaluate(document *page, const WCHAR *language, const WCHAR *text, VARIANT *out)
{
	script_engine *const one = find_engine(page, language, TRUE);
	EXCEPINFO info = {0};
	VariantInit(out);
	return one ? one->parser->lpVtbl->ParseScriptText(one->parser, text, L"window", NULL, NULL, 0, 0, SCRIPTTEXT_ISEXPRESSION, out, &info) : E_FAIL;
}

/* ---- names the scripts define ---- */

static IDispatch *names_of(script_engine *one)
{
	IDispatch *made = NULL;
	return SUCCEEDED(IActiveScript_GetScriptDispatch(one->engine, NULL, &made)) ? made : NULL;
}

/* The engine that has a name, with its dispatch; the engines may ask the window in turn, which then does not ask them again. */
static IDispatch *who_has(document *page, const WCHAR *name, DISPID *id, BOOL *visual)
{
	script_engine *one;
	IDispatch *found = NULL;
	LPOLESTR names = (LPOLESTR)name;
	if (page->finding)
		return NULL;
	page->finding = TRUE;
	for (one = page->engines; one && !found; one = one->next) {
		IDispatch *const own = names_of(one);
		if (own && SUCCEEDED(IDispatch_GetIDsOfNames(own, &IID_NULL, &names, 1, LOCALE_USER_DEFAULT, id))) {
			found = own;
			*visual = one->visual;
		} else if (own) {
			IDispatch_Release(own);
		}
	}
	page->finding = FALSE;
	return found;
}

BOOL script_has(document *page, const WCHAR *name)
{
	DISPID id;
	BOOL visual;
	IDispatch *const own = who_has(page, name, &id, &visual);
	if (own)
		IDispatch_Release(own);
	return own != NULL;
}

/* The functions of JScript are objects, which are called with the window as theirs; the procedures of VBScript are only called by name. */
HRESULT script_call(document *page, const WCHAR *name, WORD flags, VARIANT *args, int count, VARIANT *out)
{
	DISPID id;
	BOOL visual = FALSE;
	DISPPARAMS params = {NULL, NULL, count, 0};
	IDispatch *const own = who_has(page, name, &id, &visual);
	HRESULT status = S_FALSE;
	int index;
	if (own && visual) {
		status = E_OUTOFMEMORY;
		if ((params.rgvarg = allocate((count + 1) * sizeof *params.rgvarg))) {
			for (index = 0; index < count; ++index)
				params.rgvarg[count - 1 - index] = args[index];
			status = IDispatch_Invoke(own, id, &IID_NULL, LOCALE_USER_DEFAULT, flags, &params, out, NULL, NULL);
			release_memory(params.rgvarg);
		}
		status = status == S_FALSE ? S_OK : status;
	}
	if (own)
		IDispatch_Release(own);
	return status;
}

BOOL script_find(document *page, const WCHAR *name, VARIANT *out)
{
	DISPID id;
	BOOL visual;
	DISPPARAMS none = {0};
	IDispatch *const own = who_has(page, name, &id, &visual);
	HRESULT status;
	if (!own)
		return FALSE;
	status = IDispatch_Invoke(own, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET, &none, out, NULL, NULL);
	IDispatch_Release(own);
	return SUCCEEDED(status);
}

HRESULT script_store(document *page, const WCHAR *name, VARIANT *value)
{
	DISPID id, put = DISPID_PROPERTYPUT;
	BOOL visual;
	DISPPARAMS params = {value, &put, 1, 1};
	IDispatch *const own = who_has(page, name, &id, &visual);
	HRESULT status;
	if (!own)
		return S_FALSE;
	status = IDispatch_Invoke(own, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUT, &params, NULL, NULL, NULL);
	IDispatch_Release(own);
	return status;
}

BOOL call_named(document *page, const WCHAR *owner, const WCHAR *event, VARIANT *out)
{
	script_engine *one;
	WCHAR name[256];
	LPOLESTR names = name;
	BOOL called = FALSE;
	if (lstrlenW(owner) + lstrlenW(event) > 250)
		return FALSE;
	wsprintfW(name, L"%s_on%s", owner, event);
	for (one = page->engines; one && !called; one = one->next) {
		IDispatch *own;
		DISPID id;
		DISPPARAMS none = {0};
		if (!one->visual || !(own = names_of(one)))
			continue;
		if (SUCCEEDED(IDispatch_GetIDsOfNames(own, &IID_NULL, &names, 1, LOCALE_USER_DEFAULT, &id)))
			called = SUCCEEDED(IDispatch_Invoke(own, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &none, out, NULL, NULL));
		IDispatch_Release(own);
	}
	return called;
}

/* ---- functions ---- */

HRESULT call_function(IDispatch *function, IDispatch *self, VARIANT *args, int count, VARIANT *out)
{
	VARIANT few[6], *turned = count < ARRAYSIZE(few) ? few : allocate((count + 1) * sizeof *turned);
	DISPID named = DISPID_THIS;
	DISPPARAMS params = {turned, &named, count + 1, 1};
	IDispatchEx *ex;
	EXCEPINFO info = {0};
	HRESULT status;
	int index;
	if (!turned)
		return E_OUTOFMEMORY;
	turned[0].vt = VT_DISPATCH;
	turned[0].pdispVal = self;
	for (index = 0; index < count; ++index)
		turned[count - index] = args[index];
	if (self && SUCCEEDED(IDispatch_QueryInterface(function, &IID_IDispatchEx, (void **)&ex))) {
		status = IDispatchEx_InvokeEx(ex, DISPID_VALUE, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &params, out, &info, NULL);
		IDispatchEx_Release(ex);
	} else {
		DISPPARAMS plain = {turned + 1, NULL, count, 0};
		status = IDispatch_Invoke(function, DISPID_VALUE, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &plain, out, &info, NULL);
		/* A procedure that takes no event is called without it. */
		if (status == DISP_E_BADPARAMCOUNT && count) {
			plain.cArgs = 0;
			status = IDispatch_Invoke(function, DISPID_VALUE, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &plain, out, &info, NULL);
		}
	}
	SysFreeString(info.bstrSource);
	SysFreeString(info.bstrDescription);
	SysFreeString(info.bstrHelpFile);
	if (turned != few)
		release_memory(turned);
	return status;
}

IDispatch *compile_handler(document *page, node *element, const WCHAR *language, const WCHAR *text)
{
	script_engine *one;
	builder made = {0};
	VARIANT function;
	WCHAR name[40];
	const WCHAR *const colon = StrChrW(text, ':');
	IDispatch *call = NULL;
	/* "vbscript:" or "javascript:" before the text says its language. */
	if (colon && (!StrCmpNIW(text, L"vbscript:", 9) || !StrCmpNIW(text, L"javascript:", 11) || !StrCmpNIW(text, L"jscript:", 8))) {
		language = *text == 'v' || *text == 'V' ? L"vbscript" : L"javascript";
		text = colon + 1;
	}
	if (!(one = find_engine(page, language, TRUE)))
		return NULL;
	VariantInit(&function);
	if (one->visual) {
		wsprintfW(name, L"raven_handler_%d", ++one->handlers);
		add_text(&made, L"Function ");
		add_text(&made, name);
		add_text(&made, L"()\n");
		add_text(&made, text);
		add_text(&made, L"\nEnd Function\n");
		if (run_script(page, language, made.text, 0)) {
			release_memory(made.text);
			ZeroMemory(&made, sizeof made);
			add_text(&made, L"GetRef(\"");
			add_text(&made, name);
			add_text(&made, L"\")");
			evaluate(page, language, made.text, &function);
		}
	} else {
		/* The names of the element, of its form and of the document are at hand, in this order. */
		add_text(&made, L"(function(event){with(document){with(this.form||{}){with(this){");
		add_text(&made, text);
		add_text(&made, L"\n}}}})");
		evaluate(page, language, made.text, &function);
	}
	release_memory(made.text);
	if (function.vt == VT_DISPATCH && function.pdispVal) {
		call = function.pdispVal;
		IDispatch_AddRef(call);
	}
	VariantClear(&function);
	return call;
}

/* ---- the scripts of the markup ---- */

static const WCHAR *language_of(const node *script)
{
	const WCHAR *const type = attribute_of(script, L"type"), *const language = attribute_of(script, L"language");
	return type && *type ? type : language;
}

static void add_inner(const node *script, builder *into)
{
	const node *child;
	for (child = script->first; child; child = child->next)
		if (child->type == NODE_TEXT)
			add_text(into, child->text);
}

static void run_one(document *page, node *script)
{
	const WCHAR *const source = attribute_of(script, L"src"), *const language = language_of(script);
	node *const outer = page->writing;
	builder kept = page->written;
	WCHAR *text = NULL;
	if (!engine_of(language))
		return;
	if (source && *source) {
		WCHAR *const address = join_address(page, source), *kind = NULL;
		DWORD size = 0;
		BYTE *const bytes = address ? fetch(address, &size, &kind) : NULL;
		if (bytes)
			text = decode_text(bytes, size, kind, NULL);
		release_memory(bytes);
		release_memory(kind);
		release_memory(address);
	} else {
		builder own = {0};
		add_inner(script, &own);
		text = own.text;
	}
	if (!text)
		return;
	ZeroMemory(&page->written, sizeof page->written);
	page->writing = script;
	run_script(page, language, text, 0);
	release_memory(text);
	/* What the script wrote comes after it, and its scripts run next. */
	if (page->written.text && page->writing == script && script->parent)
		parse_into(script->parent, script->next, page->written.text, FALSE);
	release_memory(page->written.text);
	page->written = kept;
	page->writing = outer;
}

static BOOL is_waiting(const node *one) { return is_tag(one, L"script") && !one->ready && !attribute_of(one, L"for"); }

void run_scripts(document *page, node *top)
{
	BOOL deferred;
	object_add(&top->base);
	/* The page may be another after each script, so the search begins anew. */
	for (deferred = FALSE; deferred <= TRUE; ++deferred)
		for (;;) {
			node *one = top;
			while (one && !(is_waiting(one) && (deferred || !attribute_of(one, L"defer"))))
				one = node_after(one, top);
			if (!one || page->closing)
				break;
			one->ready = TRUE;
			object_add(&one->base);
			run_one(page, one);
			object_drop(&one->base);
		}
	if (!page->loading) {
		bind_scripts(page);
		start_parts(page, top);
	}
	object_drop(&top->base);
}

void bind_scripts(document *page)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base)) {
		const WCHAR *const owner = is_tag(one, L"script") && !one->ready ? attribute_of(one, L"for") : NULL;
		const WCHAR *const event = owner ? attribute_of(one, L"event") : NULL;
		object *target;
		node *found = NULL;
		if (!event)
			continue;
		if (!lstrcmpiW(owner, L"window"))
			target = &page->view->base;
		else if (!lstrcmpiW(owner, L"document"))
			target = &page->base.base;
		else if ((found = find_by_id(page, owner, TRUE)))
			target = &found->base;
		else
			continue;
		one->ready = TRUE;
		{
			WCHAR *const name = copy_part(event, StrCSpnW(event, L"( "));
			builder text = {0};
			IDispatch *call;
			add_inner(one, &text);
			call = text.text && name ? compile_handler(page, found, language_of(one), text.text) : NULL;
			if (call) {
				add_listener(target, name, call);
				IDispatch_Release(call);
			}
			release_memory(text.text);
			release_memory(name);
		}
	}
}
