/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Scripts of the script control that take too long, what they can do about it, and the events of the control. */
#define COBJMACROS
#include <windows.h>
#include <oleauto.h>
#include <ocidl.h>
#include "measured_lines.h"
#include "script_time_answers.inc"

static const IID no_interface;
static const IID events = {0x8b167d60, 0x8605, 0x11d0, {0xab, 0xcb, 0x00, 0xa0, 0xc9, 0x0f, 0xff, 0xc0}};

static IDispatch *control;
static int calls;

static HRESULT member(IDispatch *target, const WCHAR *name, WORD flags, VARIANT *argument, VARIANT *result, EXCEPINFO *problem)
{
	DISPID id, put = DISPID_PROPERTYPUT;
	WCHAR *names[] = {(WCHAR *)name};
	const BOOL putting = flags & DISPATCH_PROPERTYPUT;
	DISPPARAMS parameters = {argument, putting ? &put : NULL, argument ? 1 : 0, putting ? 1 : 0};
	const HRESULT status = IDispatch_GetIDsOfNames(target, &no_interface, names, 1, 0x409, &id);
	return FAILED(status) ? status : IDispatch_Invoke(target, id, &no_interface, 0x409, flags, &parameters, result, problem, NULL);
}

static LONG error_number(void)
{
	VARIANT error = {0}, value = {0};
	member(control, L"Error", DISPATCH_PROPERTYGET, NULL, &error, NULL);
	if (error.vt != VT_DISPATCH)
		return -1;
	member(error.pdispVal, L"Number", DISPATCH_PROPERTYGET, NULL, &value, NULL);
	IDispatch_Release(error.pdispVal);
	return value.lVal;
}

static HRESULT WINAPI sink_query(IDispatch *self, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDispatch) || IsEqualIID(iid, &events) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI sink_count(IDispatch *self) { return 2; }
static HRESULT WINAPI sink_types(IDispatch *self, UINT *count) { *count = 0; return S_OK; }
static HRESULT WINAPI sink_type(IDispatch *self, UINT index, LCID locale, ITypeInfo **info) { return E_NOTIMPL; }
static HRESULT WINAPI sink_names(IDispatch *self, REFIID iid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids) { return DISP_E_UNKNOWNNAME; }
static HRESULT WINAPI sink_invoke(IDispatch *self, DISPID id, REFIID iid, LCID locale, WORD flags, DISPPARAMS *parameters, VARIANT *result, EXCEPINFO *problem, UINT *wrong)
{
	if (calls++ < 3) {
		note("event %d", (int)id);
		note(" flags %x arguments %d", flags, parameters ? (int)parameters->cArgs : -1);
		note(" error %d\n", (int)error_number());
	}
	return S_OK;
}

static IDispatchVtbl sink_methods = {sink_query, sink_count, sink_count, sink_types, sink_type, sink_names, sink_invoke};
static IDispatch sink = {&sink_methods};

static void set(const WCHAR *name, VARTYPE type, LONG value)
{
	VARIANT given = {.vt = type};
	if (type == VT_BOOL)
		given.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
	else
		given.lVal = value;
	member(control, name, DISPATCH_PROPERTYPUT, &given, NULL, NULL);
}

static void language(const WCHAR *name)
{
	VARIANT given = {.vt = VT_BSTR};
	given.bstrVal = SysAllocString(name);
	member(control, L"Language", DISPATCH_PROPERTYPUT, &given, NULL, NULL);
}

static void run(const WCHAR *member_name, const WCHAR *code)
{
	VARIANT given = {.vt = VT_BSTR}, result = {0};
	EXCEPINFO problem = {0};
	given.bstrVal = SysAllocString(code);
	calls = 0;
	const HRESULT status = member(control, member_name, DISPATCH_METHOD, &given, &result, &problem);
	note("%S %x", member_name, status);
	note(" code %x", problem.scode);
	note(" [%S]", problem.bstrSource ? problem.bstrSource : L"none");
	note(" [%S]", problem.bstrDescription ? problem.bstrDescription : L"none");
	note(" vt %d %d", result.vt, result.vt == VT_I2 ? result.iVal : result.vt == VT_I4 ? (int)result.lVal : 0);
	note(" events %d error %d\n", calls, (int)error_number());
}
