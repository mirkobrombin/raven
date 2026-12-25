/* SPDX-License-Identifier: MIT */
#include "msscript.h"
#include <objsafe.h>

/* A module and the site its engine talks to. */

static const IID IID_IScriptModule = {0x70841c70, 0x067d, 0x11d0, {0x95, 0xd8, 0x00, 0xa0, 0x24, 0x63, 0xab, 0x28}};

/* IActiveScriptParse, which has an identifier for each width. */
#ifdef _WIN64
static const IID parse_id = {0xc7ef7658, 0xe1ee, 0x480e, {0x97, 0xea, 0xd5, 0x2c, 0xb4, 0xd7, 0x6d, 0x17}};
#else
static const IID parse_id = {0xbb1a2ae2, 0xa4f9, 0x11cf, {0x8f, 0x20, 0x00, 0x80, 0x5f, 0x2c, 0xd0, 0x64}};
#endif

struct module {
	msc_object base;
	IActiveScriptSite IActiveScriptSite_iface;
	IActiveScriptSiteWindow IActiveScriptSiteWindow_iface;
	/* NULL once the control has closed the module. */
	control *owner;
	WCHAR *name;
	IDispatch *object;
	IActiveScript *script;
	script_parse *parse;
};

enum {
	MODULE_CODE_OBJECT = 1000, MODULE_PROCEDURES, MODULE_ADD_CODE = 2000, MODULE_EVAL, MODULE_EXECUTE, MODULE_RUN,
};

static module *module_impl(IDispatch *iface) { return CONTAINING_RECORD(iface, module, base.base.IDispatch_iface); }
static module *site_impl(IActiveScriptSite *iface) { return CONTAINING_RECORD(iface, module, IActiveScriptSite_iface); }
static module *window_impl(IActiveScriptSiteWindow *iface) { return CONTAINING_RECORD(iface, module, IActiveScriptSiteWindow_iface); }

/* The site. */

static HRESULT WINAPI site_QueryInterface(IActiveScriptSite *iface, REFIID riid, void **out)
{
	module *const self = site_impl(iface);
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IActiveScriptSite))
		*out = iface;
	else if (IsEqualIID(riid, &IID_IActiveScriptSiteWindow))
		*out = &self->IActiveScriptSiteWindow_iface;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	IDispatch_AddRef(module_dispatch(self));
	return S_OK;
}

static ULONG WINAPI site_AddRef(IActiveScriptSite *iface) { return IDispatch_AddRef(module_dispatch(site_impl(iface))); }
static ULONG WINAPI site_Release(IActiveScriptSite *iface) { return IDispatch_Release(module_dispatch(site_impl(iface))); }

static HRESULT WINAPI site_GetLCID(IActiveScriptSite *iface, LCID *lcid)
{
	*lcid = GetUserDefaultLCID();
	return S_OK;
}

static HRESULT WINAPI site_GetItemInfo(IActiveScriptSite *iface, LPCOLESTR name, DWORD wanted, IUnknown **item, ITypeInfo **info)
{
	module *const self = site_impl(iface);
	if (wanted & SCRIPTINFO_ITYPEINFO) {
		if (!info)
			return E_POINTER;
		*info = NULL;
	}
	if (!(wanted & SCRIPTINFO_IUNKNOWN))
		return S_OK;
	if (!item)
		return E_POINTER;
	*item = NULL;
	if (self->object && !lstrcmpiW(name, self->name)) {
		*item = (IUnknown *)self->object;
		IUnknown_AddRef(*item);
	} else if (self->owner)
		*item = (IUnknown *)control_item(self->owner, name);
	return *item ? S_OK : TYPE_E_ELEMENTNOTFOUND;
}

static HRESULT WINAPI site_GetDocVersionString(IActiveScriptSite *iface, BSTR *version) { return E_NOTIMPL; }
static HRESULT WINAPI site_OnScriptTerminate(IActiveScriptSite *iface, const VARIANT *result, const EXCEPINFO *info) { return S_OK; }
static HRESULT WINAPI site_OnStateChange(IActiveScriptSite *iface, SCRIPTSTATE state) { return S_OK; }

static HRESULT WINAPI site_OnScriptError(IActiveScriptSite *iface, IActiveScriptError *error)
{
	module *const self = site_impl(iface);
	EXCEPINFO info = {0};
	DWORD context;
	ULONG line = 0;
	LONG column = 0;
	BSTR text = NULL;
	if (!self->owner || FAILED(IActiveScriptError_GetExceptionInfo(error, &info)))
		return S_OK;
	IActiveScriptError_GetSourcePosition(error, &context, &line, &column);
	/* Only an error of the text itself comes with a line of it. */
	if (FAILED(IActiveScriptError_GetSourceLineText(error, &text)))
		text = NULL;
	if (info.pfnDeferredFillIn)
		info.pfnDeferredFillIn(&info);
	control_record(self->owner, &info, text, (LONG)line + 1, column);
	SysFreeString(text);
	SysFreeString(info.bstrSource);
	SysFreeString(info.bstrDescription);
	SysFreeString(info.bstrHelpFile);
	return S_OK;
}

static HRESULT WINAPI site_OnEnterScript(IActiveScriptSite *iface) { return S_OK; }
static HRESULT WINAPI site_OnLeaveScript(IActiveScriptSite *iface) { return S_OK; }

static IActiveScriptSiteVtbl site_vtbl = {
	site_QueryInterface, site_AddRef, site_Release, site_GetLCID, site_GetItemInfo, site_GetDocVersionString, site_OnScriptTerminate,
	site_OnStateChange, site_OnScriptError, site_OnEnterScript, site_OnLeaveScript,
};

static HRESULT WINAPI window_QueryInterface(IActiveScriptSiteWindow *iface, REFIID riid, void **out)
{
	return site_QueryInterface(&window_impl(iface)->IActiveScriptSite_iface, riid, out);
}

static ULONG WINAPI window_AddRef(IActiveScriptSiteWindow *iface) { return IDispatch_AddRef(module_dispatch(window_impl(iface))); }
static ULONG WINAPI window_Release(IActiveScriptSiteWindow *iface) { return IDispatch_Release(module_dispatch(window_impl(iface))); }

static HRESULT WINAPI window_GetWindow(IActiveScriptSiteWindow *iface, HWND *window)
{
	module *const self = window_impl(iface);
	*window = NULL;
	return self->owner && control_window(self->owner, window) ? S_OK : E_FAIL;
}

static HRESULT WINAPI window_EnableModeless(IActiveScriptSiteWindow *iface, BOOL enable)
{
	module *const self = window_impl(iface);
	HWND window;
	return self->owner && control_window(self->owner, &window) ? S_OK : E_FAIL;
}

static IActiveScriptSiteWindowVtbl window_vtbl = {
	window_QueryInterface, window_AddRef, window_Release, window_GetWindow, window_EnableModeless,
};

/* What the control does with it. */

const WCHAR *module_name(const module *self) { return self->name; }
IDispatch *module_dispatch(module *self) { return sr_dispatch(self); }

HRESULT module_add_item(module *self, const WCHAR *name, DWORD flags) { return IActiveScript_AddNamedItem(self->script, name, flags); }
HRESULT module_set_state(module *self, SCRIPTSTATE state) { return IActiveScript_SetScriptState(self->script, state); }

void module_interrupt(module *self)
{
	EXCEPINFO info = {.scode = E_FAIL};
	info.bstrSource = SysAllocString(L"ScriptControl");
	info.bstrDescription = SysAllocString(L"The script was aborted because execution exceeded the specified timeout period.");
	IActiveScript_InterruptScriptThread(self->script, SCRIPTTHREADID_ALL, &info, SCRIPTINTERRUPT_RAISEEXCEPTION);
	SysFreeString(info.bstrSource);
	SysFreeString(info.bstrDescription);
}

HRESULT module_code_object(module *self, IDispatch **out)
{
	*out = NULL;
	return self->script ? IActiveScript_GetScriptDispatch(self->script, NULL, out) : E_FAIL;
}

HRESULT module_procedures(module *self, IDispatch **out)
{
	IDispatch *code;
	ITypeInfo *info;
	*out = NULL;
	HRESULT hr = module_code_object(self, &code);
	if (FAILED(hr))
		return hr;
	hr = IDispatch_GetTypeInfo(code, 0, LOCALE_USER_DEFAULT, &info);
	IDispatch_Release(code);
	if (FAILED(hr))
		return hr;
	hr = procedures_new(info, out);
	ITypeInfo_Release(info);
	return hr;
}

/* An engine that has not started keeps code for later; the control's runs it at once. */
static HRESULT started(module *self)
{
	SCRIPTSTATE state;
	const HRESULT hr = IActiveScript_GetScriptState(self->script, &state);
	if (FAILED(hr) || state == SCRIPTSTATE_STARTED || state == SCRIPTSTATE_CONNECTED)
		return hr;
	return IActiveScript_SetScriptState(self->script, SCRIPTSTATE_STARTED);
}

/* The control and the module stay while a script runs: it may let go of both, or have the control reset. */
static control *entered(module *self)
{
	control *const owner = self->owner;
	IDispatch_AddRef(module_dispatch(self));
	IDispatch_AddRef(sr_dispatch(owner));
	control_enter(owner);
	return owner;
}

static HRESULT left(module *self, control *owner, HRESULT hr)
{
	control_leave(owner);
	if (FAILED(hr))
		hr = control_failure(owner, hr);
	IDispatch_Release(module_dispatch(self));
	IDispatch_Release(sr_dispatch(owner));
	return hr;
}

HRESULT module_parse(module *self, BSTR code, DWORD flags, VARIANT *out)
{
	EXCEPINFO info = {0};
	if (out)
		VariantInit(out);
	if (!self->owner)
		return E_FAIL;
	control *const owner = entered(self);
	HRESULT hr = started(self);
	if (SUCCEEDED(hr))
		hr = self->parse->lpVtbl->ParseScriptText(self->parse, code ? code : L"", NULL, NULL, NULL, 0, 0, flags, out, &info);
	SysFreeString(info.bstrSource);
	SysFreeString(info.bstrDescription);
	SysFreeString(info.bstrHelpFile);
	return left(self, owner, hr);
}

HRESULT module_run(module *self, BSTR procedure, SAFEARRAY **arguments, VARIANT *out)
{
	SAFEARRAY *const array = arguments ? *arguments : NULL;
	DISPPARAMS params = {0};
	EXCEPINFO info = {0};
	IDispatch *code;
	DISPID id;
	VARIANT *given = NULL;
	LONG low = 0, high = -1;
	if (out)
		VariantInit(out);
	if (!self->owner)
		return E_FAIL;
	if (array) {
		VARTYPE type;
		if (SafeArrayGetDim(array) != 1 || FAILED(SafeArrayGetVartype(array, &type)) || type != VT_VARIANT)
			return DISP_E_TYPEMISMATCH;
		SafeArrayGetLBound(array, 1, &low);
		SafeArrayGetUBound(array, 1, &high);
	}
	control *const owner = entered(self);
	HRESULT hr = started(self);
	if (SUCCEEDED(hr))
		hr = module_code_object(self, &code);
	if (FAILED(hr))
		return left(self, owner, hr);
	LPOLESTR name = procedure ? procedure : L"";
	hr = IDispatch_GetIDsOfNames(code, &IID_NULL, &name, 1, LOCALE_USER_DEFAULT, &id);
	if (SUCCEEDED(hr) && high >= low && SUCCEEDED(hr = SafeArrayAccessData(array, (void **)&given))) {
		/* The last argument goes first. Each refers to the program's own, which a procedure may change. */
		params.cArgs = (UINT)(high - low + 1);
		params.rgvarg = sr_alloc(params.cArgs * sizeof(VARIANT));
		for (UINT place = 0; place < params.cArgs; place++) {
			VARIANT *const argument = &params.rgvarg[params.cArgs - 1 - place];
			if (V_VT(&given[place]) == VT_ERROR || (V_VT(&given[place]) & VT_BYREF))
				*argument = given[place];
			else {
				V_VT(argument) = VT_BYREF | VT_VARIANT;
				V_VARIANTREF(argument) = &given[place];
			}
		}
	}
	if (SUCCEEDED(hr)) {
		hr = IDispatch_Invoke(code, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &params, out, &info, NULL);
		if (hr == DISP_E_EXCEPTION) {
			hr = info.scode ? info.scode : sr_error(info.wCode);
			/* A wrong count of arguments is the caller's fault and not an error of the script, nor is the end of an engine's time. */
			if (hr != sr_error(450) && hr != E_ABORT)
				control_record(owner, &info, NULL, 0, 0);
		}
	}
	if (given)
		SafeArrayUnaccessData(array);
	sr_free(params.rgvarg);
	SysFreeString(info.bstrSource);
	SysFreeString(info.bstrDescription);
	SysFreeString(info.bstrHelpFile);
	IDispatch_Release(code);
	return left(self, owner, hr);
}

void module_close(module *self)
{
	self->owner = NULL;
	if (self->parse)
		self->parse->lpVtbl->Release(self->parse);
	self->parse = NULL;
	if (self->script) {
		IActiveScript *const script = self->script;
		self->script = NULL;
		IActiveScript_Close(script);
		IActiveScript_Release(script);
	}
	if (self->object)
		IDispatch_Release(self->object);
	self->object = NULL;
}

/* IScriptModule. */

static HRESULT WINAPI module_get_Name(IDispatch *iface, BSTR *out) { return msc_text(module_impl(iface)->name, out); }
static HRESULT WINAPI module_get_CodeObject(IDispatch *iface, IDispatch **out) { return module_code_object(module_impl(iface), out); }
static HRESULT WINAPI module_get_Procedures(IDispatch *iface, IDispatch **out) { return module_procedures(module_impl(iface), out); }

static HRESULT WINAPI module_AddCode(IDispatch *iface, BSTR code)
{
	return module_parse(module_impl(iface), code, SCRIPTTEXT_ISVISIBLE, NULL);
}

static HRESULT WINAPI module_Eval(IDispatch *iface, BSTR expression, VARIANT *out)
{
	return module_parse(module_impl(iface), expression, SCRIPTTEXT_ISEXPRESSION, out);
}

static HRESULT WINAPI module_ExecuteStatement(IDispatch *iface, BSTR statement)
{
	return module_parse(module_impl(iface), statement, SCRIPTTEXT_ISVISIBLE, NULL);
}

static HRESULT WINAPI module_Run(IDispatch *iface, BSTR procedure, SAFEARRAY **arguments, VARIANT *out)
{
	return module_run(module_impl(iface), procedure, arguments, out);
}

static const module_methods module_vtbl = {
	MSC_DISPATCH_METHODS, module_get_Name, module_get_CodeObject, module_get_Procedures, module_AddCode, module_Eval,
	module_ExecuteStatement, module_Run,
};

static const sr_member module_members[] = {
	{ L"Name", DISPID_VALUE, 0 }, { L"CodeObject", MODULE_CODE_OBJECT, 0 }, { L"Procedures", MODULE_PROCEDURES, 0 },
	{ L"AddCode", MODULE_ADD_CODE, 1 }, { L"Eval", MODULE_EVAL, 1 }, { L"ExecuteStatement", MODULE_EXECUTE, 1 }, { L"Run", MODULE_RUN, 255 },
	{ NULL },
};

/* The members that run code, which the control has under the same numbers and passes on to its first module. */
HRESULT module_invoke_code(sr_object *caller, module *self, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result)
{
	BSTR text;
	VARIANT value;
	if (sr_is_put(flags))
		return DISP_E_MEMBERNOTFOUND;
	if (!sr_arg(params, flags, 0))
		return DISP_E_PARAMNOTOPTIONAL;
	HRESULT hr = sr_text(sr_arg(params, flags, 0), &text);
	if (FAILED(hr))
		return hr;
	VariantInit(&value);
	if (id == MODULE_RUN) {
		SAFEARRAY *arguments = SafeArrayCreateVector(VT_VARIANT, 0, params->cArgs - 1);
		VARIANT *places;
		hr = arguments ? SafeArrayAccessData(arguments, (void **)&places) : E_OUTOFMEMORY;
		if (SUCCEEDED(hr)) {
			for (UINT place = 1; place < params->cArgs && SUCCEEDED(hr); place++)
				hr = VariantCopy(&places[place - 1], &params->rgvarg[params->cArgs - 1 - place]);
			SafeArrayUnaccessData(arguments);
			if (SUCCEEDED(hr))
				hr = module_run(self, text, &arguments, &value);
		}
		if (arguments)
			SafeArrayDestroy(arguments);
	} else
		hr = module_parse(self, text, id == MODULE_EVAL ? SCRIPTTEXT_ISEXPRESSION : SCRIPTTEXT_ISVISIBLE, id == MODULE_EVAL ? &value : NULL);
	SysFreeString(text);
	if (SUCCEEDED(hr) && result)
		*result = value;
	else
		VariantClear(&value);
	return told(caller, hr);
}

static HRESULT module_invoke(sr_object *self, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result)
{
	module *const item = (module *)self;
	IDispatch *made;
	if (id >= MODULE_ADD_CODE && id <= MODULE_RUN)
		return module_invoke_code(self, item, id, flags, params, result);
	if (sr_is_put(flags))
		return DISP_E_MEMBERNOTFOUND;
	switch (id) {
	case DISPID_VALUE:
		return sr_return_text(result, item->name);
	case MODULE_CODE_OBJECT:
	case MODULE_PROCEDURES: {
		const HRESULT hr = id == MODULE_PROCEDURES ? module_procedures(item, &made) : module_code_object(item, &made);
		return FAILED(hr) ? told(self, hr) : sr_return_object(result, made);
	}
	}
	return DISP_E_MEMBERNOTFOUND;
}

static void module_destroy(sr_object *self)
{
	module_close((module *)self);
	sr_free(((module *)self)->name);
}

static const sr_class module_class = {module_members, module_invoke, module_destroy, L"IScriptModule", &module_vtbl, &IID_IScriptModule};

/* Scripts of a program that asked for the safe subset may use no object that says nothing of its safety. */
static void make_safe(IActiveScript *script)
{
	IObjectSafety *safety;
	const DWORD wanted = INTERFACESAFE_FOR_UNTRUSTED_DATA | INTERFACESAFE_FOR_UNTRUSTED_CALLER;
	if (FAILED(IActiveScript_QueryInterface(script, &IID_IObjectSafety, (void **)&safety)))
		return;
	IObjectSafety_SetInterfaceSafetyOptions(safety, &IID_IActiveScript, wanted, wanted);
	IObjectSafety_Release(safety);
}

HRESULT module_new(control *owner, const WCHAR *name, IDispatch *object, module **out)
{
	module *const self = sr_object_new(&module_class, sizeof(module));
	self->IActiveScriptSite_iface.lpVtbl = &site_vtbl;
	self->IActiveScriptSiteWindow_iface.lpVtbl = &window_vtbl;
	self->owner = owner;
	self->name = sr_copy(name);
	self->object = object;
	if (object)
		IDispatch_AddRef(object);
	*out = NULL;
	HRESULT hr = CoCreateInstance(control_language(owner), NULL, CLSCTX_INPROC_SERVER, &IID_IActiveScript, (void **)&self->script);
	if (SUCCEEDED(hr))
		hr = IActiveScript_QueryInterface(self->script, &parse_id, (void **)&self->parse);
	if (SUCCEEDED(hr)) {
		if (control_is_safe(owner))
			make_safe(self->script);
		hr = self->parse->lpVtbl->InitNew(self->parse);
	}
	if (SUCCEEDED(hr))
		hr = IActiveScript_SetScriptSite(self->script, &self->IActiveScriptSite_iface);
	if (SUCCEEDED(hr) && object)
		hr = module_add_item(self, name, SCRIPTITEM_ISVISIBLE | SCRIPTITEM_GLOBALMEMBERS);
	if (SUCCEEDED(hr))
		hr = control_add_items(owner, self);
	if (SUCCEEDED(hr) && control_state(owner) != SCRIPTSTATE_INITIALIZED)
		hr = module_set_state(self, control_state(owner));
	if (FAILED(hr)) {
		module_close(self);
		IDispatch_Release(module_dispatch(self));
		return hr;
	}
	*out = self;
	return S_OK;
}
