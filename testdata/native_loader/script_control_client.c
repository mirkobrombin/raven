/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The script control: a program's own scripts, with its objects in them, their modules and their procedures. */
#define COBJMACROS
#include <windows.h>
#include <oleauto.h>
#include "measured_lines.h"
#include "script_control_answers.inc"

static const IID no_interface;

static VARIANT text(const WCHAR *value)
{
	VARIANT made = {.vt = VT_BSTR};
	made.bstrVal = SysAllocString(value);
	return made;
}

static VARIANT number(LONG value)
{
	VARIANT made = {.vt = VT_I4};
	made.lVal = value;
	return made;
}

static VARIANT object(IDispatch *value)
{
	VARIANT made = {.vt = VT_DISPATCH};
	made.pdispVal = value;
	return made;
}

static VARIANT truth(BOOL value)
{
	VARIANT made = {.vt = VT_BOOL};
	made.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
	return made;
}

/* Calls a member by name with its arguments in their order, and notes what came of it. */
static VARIANT use(IDispatch *target, const WCHAR *name, WORD flags, int count, const VARIANT *arguments)
{
	VARIANT given[6], result = {0};
	DISPID id = 0, put = DISPID_PROPERTYPUT;
	EXCEPINFO problem = {0};
	UINT wrong = 77;
	WCHAR *names[] = {(WCHAR *)name};
	if (!target)
		return result;
	HRESULT status = IDispatch_GetIDsOfNames(target, &no_interface, names, 1, 0x409, &id);
	note("%S", name);
	note(" %d %x", (int)id, status);
	if (SUCCEEDED(status)) {
		for (int index = 0; index < count; ++index)
			given[count - 1 - index] = arguments[index];
		DISPPARAMS parameters = {given, flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF) ? &put : NULL, count, flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF) ? 1 : 0};
		status = IDispatch_Invoke(target, id, &no_interface, 0x409, flags, &parameters, &result, &problem, &wrong);
		note(" = %x", status);
		if (status == DISP_E_EXCEPTION) {
			note(" code %x", problem.scode);
			note(" [%S]", problem.bstrSource ? problem.bstrSource : L"none");
			note(" [%S]", problem.bstrDescription ? problem.bstrDescription : L"none");
		}
		note(" vt %d", result.vt);
		if (result.vt == VT_BSTR)
			note(" [%S]", result.bstrVal ? result.bstrVal : L"");
		if (result.vt == VT_I4 || result.vt == VT_I2 || result.vt == VT_BOOL)
			note(" %d", result.vt == VT_I4 ? (int)result.lVal : result.iVal);
	}
	note("\n");
	return result;
}

static VARIANT get(IDispatch *target, const WCHAR *name) { return use(target, name, DISPATCH_PROPERTYGET, 0, NULL); }
static void put(IDispatch *target, const WCHAR *name, VARIANT value) { use(target, name, DISPATCH_PROPERTYPUT, 1, &value); }
static VARIANT call(IDispatch *target, const WCHAR *name, int count, const VARIANT *arguments) { return use(target, name, DISPATCH_METHOD, count, arguments); }
static VARIANT one(IDispatch *target, const WCHAR *name, const WCHAR *value)
{
	const VARIANT argument = text(value);
	return call(target, name, 1, &argument);
}
