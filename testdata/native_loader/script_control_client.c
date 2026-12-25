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

static void problems(IDispatch *control)
{
	IDispatch *const error = get(control, L"Error").pdispVal;
	get(error, L"Number");
	get(error, L"Source");
	get(error, L"Description");
	get(error, L"Text");
	get(error, L"Line");
	get(error, L"Column");
	get(error, L"HelpFile");
	get(error, L"HelpContext");
	call(error, L"Clear", 0, NULL);
	get(error, L"Number");
	IDispatch_Release(error);
}

static void procedures(IDispatch *owner)
{
	IDispatch *const list = get(owner, L"Procedures").pdispVal;
	const VARIANT count = get(list, L"Count");
	for (LONG index = 0; index <= (count.vt == VT_I4 ? count.lVal : -1) + 1; ++index) {
		const VARIANT which = number(index);
		const VARIANT procedure = use(list, L"Item", DISPATCH_PROPERTYGET, 1, &which);
		if (procedure.vt != VT_DISPATCH || !procedure.pdispVal)
			continue;
		get(procedure.pdispVal, L"Name");
		get(procedure.pdispVal, L"NumArgs");
		get(procedure.pdispVal, L"HasReturnValue");
		IDispatch_Release(procedure.pdispVal);
	}
	const VARIANT named = text(L"ADD"), missing = text(L"nobody");
	use(list, L"Item", DISPATCH_PROPERTYGET, 1, &named);
	use(list, L"Item", DISPATCH_PROPERTYGET, 1, &missing);
	const VARIANT all = get(list, L"_NewEnum");
	if (all.vt == VT_UNKNOWN || all.vt == VT_DISPATCH) {
		IEnumVARIANT *each = NULL;
		VARIANT items[8];
		ULONG got = 0;
		IUnknown_QueryInterface(all.punkVal, &IID_IEnumVARIANT, (void **)&each);
		note("each %x", each ? IEnumVARIANT_Next(each, 8, items, &got) : E_NOINTERFACE);
		note(" %d\n", got);
	}
	IDispatch_Release(list);
}

int raven_entry(void)
{
	IDispatch *control = NULL;
	CLSID class;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	HRESULT status = CLSIDFromProgID(L"MSScriptControl.ScriptControl", &class);
	if (SUCCEEDED(status))
		status = CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&control);
	/* Windows has the control for programs of 32 bits alone; Raven has it for both. */
	note("control %x\n", status);
	if (!control) {
		measured_end();
		return 0;
	}
	/* Before there is a language. */
	get(control, L"Language");
	get(control, L"State");
	get(control, L"Timeout");
	get(control, L"AllowUI");
	get(control, L"UseSafeSubset");
	get(control, L"SitehWnd");
	one(control, L"AddCode", L"x = 1");
	one(control, L"Eval", L"1 + 1");
	get(control, L"Modules");
	get(control, L"Procedures");
	get(control, L"CodeObject");
	put(control, L"Language", text(L"no such language"));
	put(control, L"Language", text(L"vbscript"));
	get(control, L"Language");
	put(control, L"Timeout", number(-2));
	put(control, L"Timeout", number(-1));
	put(control, L"State", number(1));
	get(control, L"State");
	/* Code and what it answers. */
	one(control, L"AddCode", L"Dim total\nFunction Add(a, b)\nAdd = a + b\nEnd Function\nSub keep(value)\ntotal = value\nEnd Sub\nFunction none\nEnd Function");
	one(control, L"Eval", L"Add(2, 3)");
	one(control, L"ExecuteStatement", L"keep 7");
	one(control, L"Eval", L"total * 2");
	const VARIANT add[] = {text(L"Add"), number(20), number(22)}, keep[] = {text(L"keep"), number(9)}, missing[] = {text(L"nobody")}, few[] = {text(L"Add"), number(1)};
	call(control, L"Run", 3, add);
	call(control, L"Run", 2, keep);
	call(control, L"Run", 1, missing);
	call(control, L"Run", 2, few);
	problems(control);
	procedures(control);
	/* Errors. */
	one(control, L"Eval", L"1 / 0");
	problems(control);
	one(control, L"AddCode", L"x = 1\nIf Then");
	problems(control);
	one(control, L"ExecuteStatement", L"Err.Raise 1000, \"me\", \"mine\"");
	problems(control);
	/* Objects of the program and the script's own. */
	IDispatch *const code = get(control, L"CodeObject").pdispVal;
	const VARIANT sum[] = {number(4), number(5)};
	call(code, L"Add", 2, sum);
	get(code, L"total");
	CLSID dictionary;
	IDispatch *words = NULL;
	CLSIDFromProgID(L"Scripting.Dictionary", &dictionary);
	CoCreateInstance(&dictionary, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&words);
	const VARIANT given[] = {text(L"words"), object(words), truth(FALSE)}, open[] = {text(L"opened"), object(words), truth(TRUE)}, nothing[] = {text(L"nothing"), object(NULL), truth(FALSE)};
	call(control, L"AddObject", 3, given);
	call(control, L"AddObject", 3, given);
	call(control, L"AddObject", 3, nothing);
	call(control, L"AddObject", 3, open);
	one(control, L"ExecuteStatement", L"words.Add \"one\", 1");
	one(control, L"Eval", L"words.Count");
	one(control, L"Eval", L"Exists(\"one\")");
	/* Modules. */
	IDispatch *const modules = get(control, L"Modules").pdispVal;
	get(modules, L"Count");
	const VARIANT second[] = {text(L"second"), object(NULL)}, third[] = {text(L"third"), object(words)}, first = number(1), global = text(L"Global"), last = number(4), zero = number(0);
	const VARIANT made = call(modules, L"Add", 1, second);
	call(modules, L"Add", 1, second);
	call(modules, L"Add", 2, third);
	get(modules, L"Count");
	const VARIANT main_module = use(modules, L"Item", DISPATCH_PROPERTYGET, 1, &first);
	if (main_module.vt == VT_DISPATCH)
		get(main_module.pdispVal, L"Name");
	use(modules, L"Item", DISPATCH_PROPERTYGET, 1, &global);
	use(modules, L"Item", DISPATCH_PROPERTYGET, 1, &last);
	use(modules, L"Item", DISPATCH_PROPERTYGET, 1, &zero);
	if (made.vt == VT_DISPATCH && made.pdispVal) {
		IDispatch *const module = made.pdispVal;
		get(module, L"Name");
		one(module, L"AddCode", L"Function own\nown = Add(1, 1)\nEnd Function\nDim total\ntotal = 100");
		one(module, L"Eval", L"own");
		one(module, L"Eval", L"total");
		one(control, L"Eval", L"total");
		one(control, L"Eval", L"own");
		procedures(module);
		const VARIANT own = text(L"own");
		call(module, L"Run", 1, &own);
	}
	/* From the start. */
	call(control, L"Reset", 0, NULL);
	get(modules, L"Count");
	get(control, L"State");
	one(control, L"Eval", L"total");
	one(control, L"Eval", L"words.Count");
	get(control, L"Language");
	put(control, L"Language", text(L"JScript"));
	get(control, L"Language");
	one(control, L"AddCode", L"function twice(n) { return n * 2; } var later = 5;");
	one(control, L"Eval", L"twice(later)");
	procedures(control);
	one(control, L"Eval", L"nobody()");
	problems(control);
	put(control, L"Language", text(L""));
	get(control, L"Language");
	CoUninitialize();
	measured_end();
	return 0;
}
