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

/* Every object of the library keeps why its last call by name failed. */
typedef struct {
	sr_object base;
	HRESULT failure;
} msc_object;

HRESULT WINAPI msc_Invoke(IDispatch *iface, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *params, VARIANT *result,
	EXCEPINFO *info, UINT *bad);
#define MSC_DISPATCH_METHODS {sr_QueryInterface, sr_AddRef, sr_Release, sr_GetTypeInfoCount, sr_GetTypeInfo, sr_GetIDsOfNames, msc_Invoke}

/* A member's failure on its way out of a class's invoke; success as it is. */
HRESULT told(sr_object *self, HRESULT hr);
/* Leave an error for the caller, from a script or from the control itself, and give the result back. */
HRESULT msc_failure(HRESULT hr, const WCHAR *source, const WCHAR *text);
HRESULT msc_refuse(HRESULT hr, const WCHAR *text);
HRESULT msc_text(const WCHAR *text, BSTR *out);
HRESULT msc_which(const VARIANT *index, UINT count, const WCHAR *(*name_of)(void *list, UINT place), void *list, UINT *out);
HRESULT msc_enum(IDispatch *list, UINT count, HRESULT (*item)(IDispatch *list, UINT place, IDispatch **out), IUnknown **out);

typedef struct control control;

/* A module: an engine of its own, with the program's objects in it. The control closes it on a reset; a program may hold it for longer. */
typedef struct module module;
/* The module's own object has its members in reach of the code without a name; NULL for none. */
HRESULT module_new(control *owner, const WCHAR *name, IDispatch *object, module **out);
void module_close(module *self);
const WCHAR *module_name(const module *self);
IDispatch *module_dispatch(module *self);
HRESULT module_add_item(module *self, const WCHAR *name, DWORD flags);
HRESULT module_set_state(module *self, SCRIPTSTATE state);
/* Ends what runs in the module, from another thread. */
void module_interrupt(module *self);
HRESULT module_code_object(module *self, IDispatch **out);
HRESULT module_procedures(module *self, IDispatch **out);
/* Runs text: a value comes back for an expression, whose out is not NULL. */
HRESULT module_parse(module *self, BSTR code, DWORD flags, VARIANT *out);
HRESULT module_run(module *self, BSTR procedure, SAFEARRAY **arguments, VARIANT *out);
/* The members AddCode, Eval, ExecuteStatement and Run called by name, for the module itself and for the control over its first one. */
HRESULT module_invoke_code(sr_object *caller, module *self, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result);

HRESULT procedures_new(ITypeInfo *info, IDispatch **out);

/* What a module asks of its control. */
IDispatch *control_new(void);
const CLSID *control_language(const control *self);
BOOL control_is_safe(const control *self);
SCRIPTSTATE control_state(const control *self);
/* The object behind a name, with a reference; NULL when the program gave none. */
IDispatch *control_item(control *self, const WCHAR *name);
HRESULT control_add_items(control *self, module *into);
/* The window dialogs of scripts belong to; FALSE when scripts may show none. */
BOOL control_window(const control *self, HWND *window);
/* Around each run of a script: the error of the last one goes, and the time it may take starts. */
void control_enter(control *self);
void control_leave(control *self);
/* An error of a script: kept for the Error object, told by its event, and left for the caller. */
void control_record(control *self, const EXCEPINFO *error, const WCHAR *line_text, LONG line, LONG column);
/* The failure the caller gets after a script that failed with hr. */
HRESULT control_failure(control *self, HRESULT hr);

#endif
