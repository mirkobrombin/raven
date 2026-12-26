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

static void engine(const WCHAR *language, const WCHAR *code)
{
	CLSID class;
	IActiveScript *script = NULL;
	IActiveScriptParse *parse = NULL;
	IDispatch *globals = NULL;
	ITypeInfo *info = NULL, *again = NULL;
	TYPEATTR *attributes = NULL;
	UINT count = 77;
	CLSIDFromProgID(language, &class);
	note("%S %x\n", language, CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, &IID_IActiveScript, (void **)&script));
	if (!script)
		return;
	IActiveScript_QueryInterface(script, &IID_IActiveScriptParse, (void **)&parse);
	parse->lpVtbl->InitNew(parse);
	IActiveScript_SetScriptSite(script, &site);
	note("parse %x", parse->lpVtbl->ParseScriptText(parse, code, NULL, NULL, NULL, 0, 0, 0, NULL, NULL));
	IActiveScript_SetScriptState(script, SCRIPTSTATE_STARTED);
	note(" dispatch %x", IActiveScript_GetScriptDispatch(script, NULL, &globals));
	note(" count %x", IDispatch_GetTypeInfoCount(globals, &count));
	note(" %u", count);
	note(" other %x", IDispatch_GetTypeInfo(globals, 1, 0x409, &info));
	note(" info %x", IDispatch_GetTypeInfo(globals, 0, 0x409, &info));
	note(" %d", info != NULL);
	if (info) {
		BSTR name = NULL;
		static WCHAR *twice[] = {(WCHAR *)L"twice", (WCHAR *)L"n"}, *nothing[] = {(WCHAR *)L"nothing"};
		MEMBERID ids[2] = {77, 77};
		ITypeLib *library = NULL;
		UINT place = 77;
		HREFTYPE reference = 77;
		IDispatch_GetTypeInfo(globals, 0, 0x409, &again);
		note(" same %d\n", again == info);
		ITypeInfo_GetTypeAttr(info, &attributes);
		note("kind %d", attributes->typekind);
		note(" functions %d variables %d", attributes->cFuncs, attributes->cVars);
		note(" bases %d flags %x", attributes->cImplTypes, attributes->wTypeFlags);
		note(" version %d.%d", attributes->wMajorVerNum, attributes->wMinorVerNum);
		note(" size %d vft %d", attributes->cbSizeInstance > 0, attributes->cbSizeVft > 0);
		WCHAR guid[40];
		StringFromGUID2(&attributes->guid, guid, ARRAYSIZE(guid));
		note(" guid %S", guid);
		note(" name %x", ITypeInfo_GetDocumentation(info, MEMBERID_NIL, &name, NULL, NULL, NULL));
		note(" [%S]\n", name ? name : L"none");
		functions(info, globals, attributes);
		note("ids %x", ITypeInfo_GetIDsOfNames(info, twice, 2, ids));
		note(" %d", ids[1]);
		note(" %x", ITypeInfo_GetIDsOfNames(info, nothing, 1, ids));
		note(" library %x", ITypeInfo_GetContainingTypeLib(info, &library, &place));
		note(" %u", place);
		if (library) {
			ITypeInfo *held = NULL;
			TLIBATTR *about = NULL;
			BSTR title = NULL;
			note(" holds %u", ITypeLib_GetTypeInfoCount(library));
			note(" %x", ITypeLib_GetTypeInfo(library, 0, &held));
			note(" %x", ITypeLib_GetDocumentation(library, -1, &title, NULL, NULL, NULL));
			note(" [%S]", title ? title : L"none");
			if (SUCCEEDED(ITypeLib_GetLibAttr(library, &about))) {
				StringFromGUID2(&about->guid, guid, ARRAYSIZE(guid));
				note(" %S", guid);
				note(" %d.%d", about->wMajorVerNum, about->wMinorVerNum);
				note(" %x", about->wLibFlags);
				ITypeLib_ReleaseTLibAttr(library, about);
			}
			if (held)
				ITypeInfo_Release(held);
			ITypeLib_Release(library);
		}
		note(" base %x", ITypeInfo_GetRefTypeOfImplType(info, 0, &reference));
		ITypeInfo *base = NULL;
		note(" %x", ITypeInfo_GetRefTypeInfo(info, reference, &base));
		if (base) {
			ITypeInfo_GetDocumentation(base, MEMBERID_NIL, &name, NULL, NULL, NULL);
			note(" [%S]", name ? name : L"none");
			ITypeInfo_Release(base);
		}
		VARIANT argument = {.vt = VT_I4}, result = {0};
		argument.lVal = 21;
		DISPPARAMS parameters = {&argument, NULL, 1, 0};
		ITypeInfo_GetIDsOfNames(info, twice, 1, ids);
		note(" call %x", ITypeInfo_Invoke(info, globals, ids[0], DISPATCH_METHOD, &parameters, &result, NULL, NULL));
		note(" %d %d\n", result.vt, result.vt == VT_I4 ? (int)result.lVal : 0);
		ITypeInfo_ReleaseTypeAttr(info, attributes);
		/* What comes in later is not in what was handed out before. */
		parse->lpVtbl->ParseScriptText(parse, language[0] == 'V' ? L"Sub late\nEnd Sub" : L"function late() {}", NULL, NULL, NULL, 0, 0, 0, NULL, NULL);
		ITypeInfo_GetTypeAttr(info, &attributes);
		note("later %d", attributes->cFuncs);
		ITypeInfo_ReleaseTypeAttr(info, attributes);
		ITypeInfo_Release(again);
		ITypeInfo_Release(info);
		if (SUCCEEDED(IDispatch_GetTypeInfo(globals, 0, 0x409, &info))) {
			ITypeInfo_GetTypeAttr(info, &attributes);
			note(" %d", attributes->cFuncs);
			ITypeInfo_ReleaseTypeAttr(info, attributes);
			ITypeInfo_Release(info);
		}
	}
	note("\n");
	IDispatch_Release(globals);
	IActiveScript_Close(script);
	parse->lpVtbl->Release(parse);
	IActiveScript_Release(script);
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	engine(L"VBScript", L"Dim number\nConst fixed = 3\nSub hello\nEnd Sub\nFunction Twice(n)\nTwice = n * 2\nEnd Function\nPrivate Sub quiet(a, ByVal b)\nEnd Sub\nnumber = 1");
	engine(L"JScript", L"var number = 1; function hello() {} function twice(n) { return n * 2; } var other = function (a, b) {};");
	CoUninitialize();
	measured_end();
	return 0;
}
