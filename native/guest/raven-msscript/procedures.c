/* SPDX-License-Identifier: MIT */
#include "msscript.h"

/* The procedures of a module, read from the type information its script gives. The list is what the script had when it was asked for. */

static const IID IID_IScriptProcedure = {0x70841c73, 0x067d, 0x11d0, {0x95, 0xd8, 0x00, 0xa0, 0x24, 0x63, 0xab, 0x28}};
static const IID IID_IScriptProcedureCollection = {0x70841c71, 0x067d, 0x11d0, {0x95, 0xd8, 0x00, 0xa0, 0x24, 0x63, 0xab, 0x28}};

typedef struct {
	msc_object base;
	BSTR name;
	LONG arguments;
	BOOL returns;
} procedure;

typedef struct {
	msc_object base;
	IDispatch **items;
	UINT count;
} procedures;

enum { PROCEDURE_ARGUMENTS = 100, PROCEDURE_RETURNS, PROCEDURES_COUNT = 1 };

static procedure *procedure_impl(IDispatch *iface) { return CONTAINING_RECORD(iface, procedure, base.base.IDispatch_iface); }
static procedures *procedures_impl(IDispatch *iface) { return CONTAINING_RECORD(iface, procedures, base.base.IDispatch_iface); }

static HRESULT WINAPI procedure_get_Name(IDispatch *iface, BSTR *out) { return msc_text(procedure_impl(iface)->name, out); }

static HRESULT WINAPI procedure_get_NumArgs(IDispatch *iface, LONG *out)
{
	*out = procedure_impl(iface)->arguments;
	return S_OK;
}

static HRESULT WINAPI procedure_get_HasReturnValue(IDispatch *iface, VARIANT_BOOL *out)
{
	*out = procedure_impl(iface)->returns ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static const procedure_methods procedure_vtbl = {
	MSC_DISPATCH_METHODS, procedure_get_Name, procedure_get_NumArgs, procedure_get_HasReturnValue,
};

static const sr_member procedure_members[] = {
	{ L"Name", DISPID_VALUE, 0 }, { L"NumArgs", PROCEDURE_ARGUMENTS, 0 }, { L"HasReturnValue", PROCEDURE_RETURNS, 0 }, { NULL },
};

static HRESULT procedure_invoke(sr_object *self, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result)
{
	procedure *const item = (procedure *)self;
	if (sr_is_put(flags))
		return DISP_E_MEMBERNOTFOUND;
	switch (id) {
	case DISPID_VALUE:
		return sr_return_text(result, item->name);
	case PROCEDURE_ARGUMENTS:
		return sr_return_long(result, item->arguments);
	case PROCEDURE_RETURNS:
		return sr_return_bool(result, item->returns);
	}
	return DISP_E_MEMBERNOTFOUND;
}

static void procedure_destroy(sr_object *self) { SysFreeString(((procedure *)self)->name); }

static const sr_class procedure_class = {
	procedure_members, procedure_invoke, procedure_destroy, L"IScriptProcedure", &procedure_vtbl, &IID_IScriptProcedure,
};

/* The collection. */

static const WCHAR *procedure_name(void *list, UINT place) { return procedure_impl(((procedures *)list)->items[place])->name; }

static HRESULT procedure_at(IDispatch *iface, UINT place, IDispatch **out)
{
	*out = procedures_impl(iface)->items[place];
	IDispatch_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI procedures_get__NewEnum(IDispatch *iface, IUnknown **out)
{
	return msc_enum(iface, procedures_impl(iface)->count, procedure_at, out);
}

static HRESULT WINAPI procedures_get_Item(IDispatch *iface, VARIANT index, IDispatch **out)
{
	procedures *const self = procedures_impl(iface);
	UINT place;
	*out = NULL;
	const HRESULT hr = msc_which(&index, self->count, procedure_name, self, &place);
	return FAILED(hr) ? hr : procedure_at(iface, place, out);
}

static HRESULT WINAPI procedures_get_Count(IDispatch *iface, LONG *out)
{
	*out = (LONG)procedures_impl(iface)->count;
	return S_OK;
}

static const procedures_methods procedures_vtbl = {
	MSC_DISPATCH_METHODS, procedures_get__NewEnum, procedures_get_Item, procedures_get_Count,
};

static const sr_member procedures_members[] = {
	{ L"Item", DISPID_VALUE, 1 }, { L"Count", PROCEDURES_COUNT, 0 }, { L"_NewEnum", DISPID_NEWENUM, 0 }, { NULL },
};

static HRESULT procedures_invoke(sr_object *self, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result)
{
	IDispatch *const iface = &self->IDispatch_iface;
	if (sr_is_put(flags))
		return DISP_E_MEMBERNOTFOUND;
	switch (id) {
	case DISPID_VALUE: {
		VARIANT *const index = sr_arg(params, flags, 0);
		IDispatch *item;
		if (!index)
			return DISP_E_PARAMNOTOPTIONAL;
		const HRESULT hr = procedures_get_Item(iface, *index, &item);
		return FAILED(hr) ? told(self, hr) : sr_return_object(result, item);
	}
	case PROCEDURES_COUNT:
		return sr_return_long(result, (LONG)((procedures *)self)->count);
	case DISPID_NEWENUM:
		if (!result)
			return S_OK;
		V_VT(result) = VT_UNKNOWN;
		return told(self, procedures_get__NewEnum(iface, &V_UNKNOWN(result)));
	}
	return DISP_E_MEMBERNOTFOUND;
}

static void procedures_destroy(sr_object *self)
{
	procedures *const list = (procedures *)self;
	for (UINT place = 0; place < list->count; place++)
		IDispatch_Release(list->items[place]);
	sr_free(list->items);
}

static const sr_class procedures_class = {
	procedures_members, procedures_invoke, procedures_destroy, L"IScriptProcedureCollection", &procedures_vtbl, &IID_IScriptProcedureCollection,
};

HRESULT procedures_new(ITypeInfo *info, IDispatch **out)
{
	TYPEATTR *attributes;
	*out = NULL;
	HRESULT hr = ITypeInfo_GetTypeAttr(info, &attributes);
	if (FAILED(hr))
		return hr;
	procedures *const list = sr_object_new(&procedures_class, sizeof(procedures));
	list->items = sr_alloc((attributes->cFuncs ? attributes->cFuncs : 1) * sizeof(IDispatch *));
	for (UINT index = 0; index < attributes->cFuncs; index++) {
		FUNCDESC *function;
		BSTR name = NULL;
		UINT named = 0;
		if (FAILED(ITypeInfo_GetFuncDesc(info, index, &function)))
			continue;
		if (function->invkind == INVOKE_FUNC && SUCCEEDED(ITypeInfo_GetNames(info, function->memid, &name, 1, &named)) && named) {
			procedure *const item = sr_object_new(&procedure_class, sizeof(procedure));
			item->name = name;
			item->arguments = function->cParams;
			item->returns = function->elemdescFunc.tdesc.vt != VT_VOID;
			list->items[list->count++] = sr_dispatch(item);
		}
		ITypeInfo_ReleaseFuncDesc(info, function);
	}
	ITypeInfo_ReleaseTypeAttr(info, attributes);
	*out = sr_dispatch(list);
	return S_OK;
}
