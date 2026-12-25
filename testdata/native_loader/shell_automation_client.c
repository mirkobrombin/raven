/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Shell.Application as scripts use it: folders and what is in them, their details, shortcuts, ZIP archives filled and emptied by copying, and what the
 * shell tells of the system. */
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <shlwapi.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;
static IDispatch *shell;
static WCHAR folder[MAX_PATH], path[MAX_PATH], packed[MAX_PATH], taken[MAX_PATH];

/* ---- calling by name ---- */

static VARIANT text(const WCHAR *value)
{
	VARIANT made;
	made.vt = VT_BSTR;
	made.bstrVal = SysAllocString(value);
	return made;
}

static VARIANT number(LONG value)
{
	VARIANT made;
	made.vt = VT_I4;
	made.lVal = value;
	return made;
}

static VARIANT object(IDispatch *value)
{
	VARIANT made;
	made.vt = VT_DISPATCH;
	made.pdispVal = value;
	return made;
}

/* The arguments go in the order they are written in. */
static HRESULT call(IDispatch *on, const WCHAR *name, WORD kind, VARIANT *out, int count, VARIANT first, VARIANT second)
{
	WCHAR *names = (WCHAR *)name;
	DISPID id, put = DISPID_PROPERTYPUT;
	VARIANT arguments[2];
	DISPPARAMS given = {arguments, kind == DISPATCH_PROPERTYPUT ? &put : NULL, (UINT)count, kind == DISPATCH_PROPERTYPUT};
	const HRESULT status = IDispatch_GetIDsOfNames(on, &IID_NULL, &names, 1, 0, &id);
	arguments[count == 2] = first;
	arguments[count != 2] = second;
	if (out)
		VariantInit(out);
	return status ? status : IDispatch_Invoke(on, id, &IID_NULL, 0, kind, &given, out, NULL, NULL);
}

#define GET(on, name, out) call(on, name, DISPATCH_PROPERTYGET | DISPATCH_METHOD, out, 0, number(0), number(0))
#define ASK(on, name, out, first) call(on, name, DISPATCH_PROPERTYGET | DISPATCH_METHOD, out, 1, first, number(0))
#define ASK_TWO(on, name, out, first, second) call(on, name, DISPATCH_PROPERTYGET | DISPATCH_METHOD, out, 2, first, second)

static IDispatch *get(IDispatch *on, const WCHAR *name)
{
	VARIANT out;
	return on && !GET(on, name, &out) && out.vt == VT_DISPATCH ? out.pdispVal : NULL;
}

static IDispatch *ask(IDispatch *on, const WCHAR *name, VARIANT what)
{
	VARIANT out;
	return on && !ASK(on, name, &out, what) && out.vt == VT_DISPATCH ? out.pdispVal : NULL;
}

static BOOL says(IDispatch *on, const WCHAR *name, const WCHAR *expected)
{
	VARIANT out;
	return on && !GET(on, name, &out) && out.vt == VT_BSTR && !lstrcmpiW(out.bstrVal, expected);
}

static LONG count_of(IDispatch *list)
{
	VARIANT out;
	return list && !GET(list, L"Count", &out) && out.vt == VT_I4 ? out.lVal : -1;
}

static BOOL is(IDispatch *on, const WCHAR *name)
{
	VARIANT out;
	return on && !GET(on, name, &out) && out.vt == VT_BOOL && out.boolVal;
}

/* ---- files ---- */
