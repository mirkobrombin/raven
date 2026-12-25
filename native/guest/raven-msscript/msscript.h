/* SPDX-License-Identifier: MIT */
#ifndef RAVEN_MSSCRIPT_MSSCRIPT_H
#define RAVEN_MSSCRIPT_MSSCRIPT_H

#include "../raven-scrrun/object.h"
#include <activscp.h>
#include <ocidl.h>
#include <olectl.h>

#ifdef _WIN64
typedef IActiveScriptParse64 script_parse;
typedef IActiveScriptParse64Vtbl script_parse_methods;
typedef DWORDLONG script_cookie;
#else
typedef IActiveScriptParse32 script_parse;
typedef IActiveScriptParse32Vtbl script_parse_methods;
typedef DWORD script_cookie;
#endif

/* The interfaces of the script control. Each goes on from IDispatch; programs of Visual Basic call them by their tables, others by name. */

typedef struct {
	IDispatchVtbl dispatch;
	HRESULT (WINAPI *get_Name)(IDispatch *self, BSTR *out);
	HRESULT (WINAPI *get_NumArgs)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *get_HasReturnValue)(IDispatch *self, VARIANT_BOOL *out);
} procedure_methods;

typedef struct {
	IDispatchVtbl dispatch;
	HRESULT (WINAPI *get__NewEnum)(IDispatch *self, IUnknown **out);
	HRESULT (WINAPI *get_Item)(IDispatch *self, VARIANT index, IDispatch **out);
	HRESULT (WINAPI *get_Count)(IDispatch *self, LONG *out);
} procedures_methods;

typedef struct {
	IDispatchVtbl dispatch;
	HRESULT (WINAPI *get_Name)(IDispatch *self, BSTR *out);
	HRESULT (WINAPI *get_CodeObject)(IDispatch *self, IDispatch **out);
	HRESULT (WINAPI *get_Procedures)(IDispatch *self, IDispatch **out);
	HRESULT (WINAPI *AddCode)(IDispatch *self, BSTR code);
	HRESULT (WINAPI *Eval)(IDispatch *self, BSTR expression, VARIANT *out);
	HRESULT (WINAPI *ExecuteStatement)(IDispatch *self, BSTR statement);
	HRESULT (WINAPI *Run)(IDispatch *self, BSTR procedure, SAFEARRAY **arguments, VARIANT *out);
} module_methods;

typedef struct {
	IDispatchVtbl dispatch;
	HRESULT (WINAPI *get__NewEnum)(IDispatch *self, IUnknown **out);
	HRESULT (WINAPI *get_Item)(IDispatch *self, VARIANT index, IDispatch **out);
	HRESULT (WINAPI *get_Count)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *Add)(IDispatch *self, BSTR name, VARIANT *object, IDispatch **out);
} modules_methods;

typedef struct {
	IDispatchVtbl dispatch;
	HRESULT (WINAPI *get_Number)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *get_Source)(IDispatch *self, BSTR *out);
	HRESULT (WINAPI *get_Description)(IDispatch *self, BSTR *out);
	HRESULT (WINAPI *get_HelpFile)(IDispatch *self, BSTR *out);
	HRESULT (WINAPI *get_HelpContext)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *get_Text)(IDispatch *self, BSTR *out);
	HRESULT (WINAPI *get_Line)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *get_Column)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *Clear)(IDispatch *self);
} error_methods;

typedef struct {
	IDispatchVtbl dispatch;
	HRESULT (WINAPI *get_Language)(IDispatch *self, BSTR *out);
	HRESULT (WINAPI *put_Language)(IDispatch *self, BSTR language);
	HRESULT (WINAPI *get_State)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *put_State)(IDispatch *self, LONG state);
	HRESULT (WINAPI *put_SitehWnd)(IDispatch *self, LONG window);
	HRESULT (WINAPI *get_SitehWnd)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *get_Timeout)(IDispatch *self, LONG *out);
	HRESULT (WINAPI *put_Timeout)(IDispatch *self, LONG milliseconds);
	HRESULT (WINAPI *get_AllowUI)(IDispatch *self, VARIANT_BOOL *out);
	HRESULT (WINAPI *put_AllowUI)(IDispatch *self, VARIANT_BOOL allowed);
	HRESULT (WINAPI *get_UseSafeSubset)(IDispatch *self, VARIANT_BOOL *out);
	HRESULT (WINAPI *put_UseSafeSubset)(IDispatch *self, VARIANT_BOOL safe);
	HRESULT (WINAPI *get_Modules)(IDispatch *self, IDispatch **out);
	HRESULT (WINAPI *get_Error)(IDispatch *self, IDispatch **out);
	HRESULT (WINAPI *get_CodeObject)(IDispatch *self, IDispatch **out);
	HRESULT (WINAPI *get_Procedures)(IDispatch *self, IDispatch **out);
	HRESULT (WINAPI *AboutBox)(IDispatch *self);
	HRESULT (WINAPI *AddObject)(IDispatch *self, BSTR name, IDispatch *object, VARIANT_BOOL add_members);
	HRESULT (WINAPI *Reset)(IDispatch *self);
	HRESULT (WINAPI *AddCode)(IDispatch *self, BSTR code);
	HRESULT (WINAPI *Eval)(IDispatch *self, BSTR expression, VARIANT *out);
	HRESULT (WINAPI *ExecuteStatement)(IDispatch *self, BSTR statement);
	HRESULT (WINAPI *Run)(IDispatch *self, BSTR procedure, SAFEARRAY **arguments, VARIANT *out);
} control_methods;
