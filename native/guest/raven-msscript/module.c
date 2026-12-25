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
