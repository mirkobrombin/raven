/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What the scripting engines tell of a script's own procedures and variables through type information. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <oleauto.h>
#include <activscp.h>
#include "measured_lines.h"
#include "script_types_answers.inc"

static const IID no_interface;

static HRESULT WINAPI site_query(IActiveScriptSite *self, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IActiveScriptSite) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI site_count(IActiveScriptSite *self) { return 2; }
static HRESULT WINAPI site_locale(IActiveScriptSite *self, LCID *locale) { *locale = 0x409; return S_OK; }
static HRESULT WINAPI site_item(IActiveScriptSite *self, LPCOLESTR name, DWORD mask, IUnknown **item, ITypeInfo **info) { return TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI site_version(IActiveScriptSite *self, BSTR *version) { return E_NOTIMPL; }
static HRESULT WINAPI site_end(IActiveScriptSite *self, const VARIANT *result, const EXCEPINFO *info) { return S_OK; }
static HRESULT WINAPI site_state(IActiveScriptSite *self, SCRIPTSTATE state) { return S_OK; }
static HRESULT WINAPI site_error(IActiveScriptSite *self, IActiveScriptError *error) { return S_OK; }
static HRESULT WINAPI site_event(IActiveScriptSite *self) { return S_OK; }

static IActiveScriptSiteVtbl site_methods = {site_query, site_count, site_count, site_locale, site_item, site_version, site_end, site_state, site_error, site_event, site_event};
static IActiveScriptSite site = {&site_methods};

static void functions(ITypeInfo *info, IDispatch *script, const TYPEATTR *attributes)
{
	for (UINT index = 0; index <= attributes->cFuncs; ++index) {
		FUNCDESC *function = NULL;
		BSTR names[8] = {0}, text = NULL, name = NULL;
		UINT count = 0;
		DISPID id = 0;
		const HRESULT result = ITypeInfo_GetFuncDesc(info, index, &function);
		note(" function %u %x", index, result);
		if (FAILED(result)) {
			note("\n");
			continue;
		}
		note(" names %x", ITypeInfo_GetNames(info, function->memid, names, ARRAYSIZE(names), &count));
		note(" %u", count);
		for (UINT which = 0; which < count; ++which)
			note(" [%S]", names[which]);
		note(" id %d", SUCCEEDED(IDispatch_GetIDsOfNames(script, &no_interface, names, 1, 0x409, &id)) && id == function->memid);
		note(" kind %d %d", function->funckind, function->invkind);
		note(" call %d params %d", function->callconv, function->cParams);
		note(" optional %d scodes %d", function->cParamsOpt, function->cScodes);
		note(" vft %d flags %x", (int)function->oVft, function->wFuncFlags);
		note(" type %d", function->elemdescFunc.tdesc.vt);
		for (int which = 0; which < function->cParams; ++which) {
			note(" %d", function->lprgelemdescParam[which].tdesc.vt);
			note(":%x", function->lprgelemdescParam[which].paramdesc.wParamFlags);
		}
		note(" said %x", ITypeInfo_GetDocumentation(info, function->memid, &name, &text, NULL, NULL));
		note(" [%S]", name ? name : L"none");
		note(" [%S]\n", text ? text : L"none");
		ITypeInfo_ReleaseFuncDesc(info, function);
	}
	for (UINT index = 0; index <= attributes->cVars; ++index) {
		VARDESC *variable = NULL;
		BSTR name = NULL;
		UINT count = 0;
		const HRESULT result = ITypeInfo_GetVarDesc(info, index, &variable);
		note(" variable %u %x", index, result);
		if (FAILED(result)) {
			note("\n");
			continue;
		}
		note(" %x", ITypeInfo_GetNames(info, variable->memid, &name, 1, &count));
		note(" [%S]", name ? name : L"none");
		note(" kind %d type %d", variable->varkind, variable->elemdescVar.tdesc.vt);
		note(" flags %x\n", variable->wVarFlags);
		ITypeInfo_ReleaseVarDesc(info, variable);
	}
}
