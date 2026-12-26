/* SPDX-License-Identifier: MIT */
#include "msscript.h"

/* The control: its settings, the objects of the program, the modules, the last error and the events that tell of it. */

static const IID IID_IScriptControl = {0x0e59f1d3, 0x1fbe, 0x11d0, {0x8f, 0xf2, 0x00, 0xa0, 0xd1, 0x00, 0x38, 0xbc}};
static const IID IID_IScriptModuleCollection = {0x70841c6f, 0x067d, 0x11d0, {0x95, 0xd8, 0x00, 0xa0, 0x24, 0x63, 0xab, 0x28}};
static const IID IID_IScriptError = {0x70841c78, 0x067d, 0x11d0, {0x95, 0xd8, 0x00, 0xa0, 0x24, 0x63, 0xab, 0x28}};
static const IID DIID_DScriptControlSource = {0x8b167d60, 0x8605, 0x11d0, {0xab, 0xcb, 0x00, 0xa0, 0xc9, 0x0f, 0xff, 0xc0}};

#define NO_TIMEOUT -1
#define DEFAULT_TIMEOUT 10000
#define INVALID_VALUE 380

enum { EVENT_ERROR = 3000, EVENT_TIMEOUT };

enum {
	CONTROL_CODE_OBJECT = 1000, CONTROL_PROCEDURES, CONTROL_LANGUAGE = 1500, CONTROL_STATE, CONTROL_WINDOW, CONTROL_TIMEOUT, CONTROL_ALLOW_UI,
	CONTROL_SAFE_SUBSET, CONTROL_MODULES, CONTROL_ERROR, CONTROL_ADD_CODE = 2000, CONTROL_EVAL, CONTROL_EXECUTE, CONTROL_RUN,
	CONTROL_ADD_OBJECT = 2500, CONTROL_RESET, CONTROL_ABOUT = -552,
};

typedef struct {
	WCHAR *name;
	IDispatch *object;
	BOOL global;
} program_object;

/* The last error of a script. It outlives the control when a program holds it. */
typedef struct {
	msc_object base;
	LONG number, line, column;
	DWORD help_context;
	BSTR source, description, help_file, text;
} script_error;

typedef struct {
	msc_object base;
	control *owner;
} modules;

/* A program's sink for the events. */
typedef struct {
	IDispatch *sink;
	DWORD cookie;
} connection;

struct control {
	msc_object base;
	IConnectionPointContainer IConnectionPointContainer_iface;
	IConnectionPoint IConnectionPoint_iface;
	WCHAR *language;
	CLSID engine;
	SCRIPTSTATE state;
	HWND window;
	LONG timeout;
	BOOL allow_ui, safe_subset;
	module **items;
	UINT count;
	program_object *objects;
	UINT object_count;
	script_error *error;
	/* The script reported an error since the outermost run began; its number is what the caller gets. */
	HRESULT recorded;
	UINT depth;
	HANDLE timer;
	/* Over the list of modules, which the timer's thread reads. */
	SRWLOCK lock;
	/* The time was over and nobody wanted to go on. */
	LONG timed_out;
	connection *connections;
	UINT connection_count;
	DWORD last_cookie;
};

static control *control_impl(IDispatch *iface) { return CONTAINING_RECORD(iface, control, base.base.IDispatch_iface); }
static control *container_impl(IConnectionPointContainer *iface) { return CONTAINING_RECORD(iface, control, IConnectionPointContainer_iface); }
static control *point_impl(IConnectionPoint *iface) { return CONTAINING_RECORD(iface, control, IConnectionPoint_iface); }

/* The Error object. */

static script_error *error_impl(IDispatch *iface) { return CONTAINING_RECORD(iface, script_error, base.base.IDispatch_iface); }

static HRESULT WINAPI error_get_Number(IDispatch *iface, LONG *out) { *out = error_impl(iface)->number; return S_OK; }
static HRESULT WINAPI error_get_Source(IDispatch *iface, BSTR *out) { return msc_text(error_impl(iface)->source, out); }
static HRESULT WINAPI error_get_Description(IDispatch *iface, BSTR *out) { return msc_text(error_impl(iface)->description, out); }
static HRESULT WINAPI error_get_HelpFile(IDispatch *iface, BSTR *out) { return msc_text(error_impl(iface)->help_file, out); }
static HRESULT WINAPI error_get_HelpContext(IDispatch *iface, LONG *out) { *out = (LONG)error_impl(iface)->help_context; return S_OK; }
static HRESULT WINAPI error_get_Text(IDispatch *iface, BSTR *out) { return msc_text(error_impl(iface)->text, out); }
static HRESULT WINAPI error_get_Line(IDispatch *iface, LONG *out) { *out = error_impl(iface)->line; return S_OK; }
static HRESULT WINAPI error_get_Column(IDispatch *iface, LONG *out) { *out = error_impl(iface)->column; return S_OK; }

static HRESULT WINAPI error_Clear(IDispatch *iface)
{
	script_error *const self = error_impl(iface);
	SysFreeString(self->source);
	SysFreeString(self->description);
	SysFreeString(self->help_file);
	SysFreeString(self->text);
	self->source = self->description = self->help_file = self->text = NULL;
	self->number = self->line = self->column = 0;
	self->help_context = 0;
	return S_OK;
}

static const error_methods error_vtbl = {
	MSC_DISPATCH_METHODS, error_get_Number, error_get_Source, error_get_Description, error_get_HelpFile, error_get_HelpContext,
	error_get_Text, error_get_Line, error_get_Column, error_Clear,
};

enum { ERROR_NUMBER = 201, ERROR_SOURCE, ERROR_DESCRIPTION, ERROR_HELP_FILE, ERROR_HELP_CONTEXT, ERROR_LINE, ERROR_CLEAR = 208, ERROR_TEXT = -517, ERROR_COLUMN = -529 };

static const sr_member error_members[] = {
	{ L"Number", ERROR_NUMBER, 0 }, { L"Source", ERROR_SOURCE, 0 }, { L"Description", ERROR_DESCRIPTION, 0 },
	{ L"HelpFile", ERROR_HELP_FILE, 0 }, { L"HelpContext", ERROR_HELP_CONTEXT, 0 }, { L"Text", ERROR_TEXT, 0 }, { L"Line", ERROR_LINE, 0 },
	{ L"Column", ERROR_COLUMN, 0 }, { L"Clear", ERROR_CLEAR, 0 }, { NULL },
};

static HRESULT error_invoke(sr_object *object, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result)
{
	script_error *const self = (script_error *)object;
	if (sr_is_put(flags))
		return DISP_E_MEMBERNOTFOUND;
	switch (id) {
	case ERROR_NUMBER:
		return sr_return_long(result, self->number);
	case ERROR_SOURCE:
		return sr_return_text(result, self->source);
	case ERROR_DESCRIPTION:
		return sr_return_text(result, self->description);
	case ERROR_HELP_FILE:
		return sr_return_text(result, self->help_file);
	case ERROR_HELP_CONTEXT:
		return sr_return_long(result, (LONG)self->help_context);
	case ERROR_TEXT:
		return sr_return_text(result, self->text);
	case ERROR_LINE:
		return sr_return_long(result, self->line);
	case ERROR_COLUMN:
		return sr_return_long(result, self->column);
	case ERROR_CLEAR:
		return error_Clear(&object->IDispatch_iface);
	}
	return DISP_E_MEMBERNOTFOUND;
}

static void error_destroy(sr_object *self) { error_Clear(&self->IDispatch_iface); }

static const sr_class error_class = {error_members, error_invoke, error_destroy, L"IScriptError", &error_vtbl, &IID_IScriptError};

/* Events. */

static void fire(control *self, DISPID event)
{
	DISPPARAMS none = {0};
	/* A sink may end its connection, or make another, from within the event. */
	const UINT count = self->connection_count;
	IDispatch **const sinks = sr_alloc((count ? count : 1) * sizeof(IDispatch *));
	for (UINT place = 0; place < count; place++) {
		sinks[place] = self->connections[place].sink;
		IDispatch_AddRef(sinks[place]);
	}
	for (UINT place = 0; place < count; place++) {
		IDispatch_Invoke(sinks[place], event, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &none, NULL, NULL, NULL);
		IDispatch_Release(sinks[place]);
	}
	sr_free(sinks);
}

/* What modules ask. */

const CLSID *control_language(const control *self) { return &self->engine; }
BOOL control_is_safe(const control *self) { return self->safe_subset; }
SCRIPTSTATE control_state(const control *self) { return self->state; }

BOOL control_window(const control *self, HWND *window)
{
	*window = self->allow_ui ? self->window : NULL;
	return self->allow_ui;
}

IDispatch *control_item(control *self, const WCHAR *name)
{
	IDispatch *found = NULL;
	for (UINT place = 0; place < self->object_count && !found; place++)
		if (!lstrcmpiW(self->objects[place].name, name))
			found = self->objects[place].object;
	if (found) {
		IDispatch_AddRef(found);
		return found;
	}
	/* The first module's own procedures and variables, which the others reach. */
	if (self->count && !lstrcmpiW(module_name(self->items[0]), name))
		module_code_object(self->items[0], &found);
	return found;
}

HRESULT control_add_items(control *self, module *into)
{
	/* A name the first module has is its own there, also when an object has a member of that name. */
	HRESULT hr = self->count ? module_add_item(into, module_name(self->items[0]), SCRIPTITEM_ISVISIBLE | SCRIPTITEM_GLOBALMEMBERS) : S_OK;
	for (UINT place = 0; place < self->object_count && SUCCEEDED(hr); place++)
		hr = module_add_item(into, self->objects[place].name, SCRIPTITEM_ISVISIBLE | (self->objects[place].global ? SCRIPTITEM_GLOBALMEMBERS : 0));
	return hr;
}

/* The time a script may take is over: on a thread of its own, since the script's is busy. */
static void CALLBACK time_over(void *context, BOOLEAN fired)
{
	control *const self = context;
	if (self->allow_ui && MessageBoxW(self->window, L"A script is taking longer than expected to finish.\n\nDo you want to end it?",
		L"Script Control", MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND) != IDYES)
		return;
	InterlockedExchange(&self->timed_out, TRUE);
	AcquireSRWLockShared(&self->lock);
	for (UINT place = 0; place < self->count; place++)
		module_interrupt(self->items[place]);
	ReleaseSRWLockShared(&self->lock);
}

void control_enter(control *self)
{
	if (self->depth++)
		return;
	error_Clear(sr_dispatch(self->error));
	self->recorded = S_OK;
	self->timed_out = FALSE;
	if (self->timeout != NO_TIMEOUT)
		CreateTimerQueueTimer(&self->timer, NULL, time_over, self, (DWORD)self->timeout, (DWORD)self->timeout, WT_EXECUTELONGFUNCTION);
}

void control_leave(control *self)
{
	if (--self->depth)
		return;
	/* The timer's question, when it is open, is waited for. */
	if (self->timer)
		DeleteTimerQueueTimer(NULL, self->timer, INVALID_HANDLE_VALUE);
	self->timer = NULL;
	if (self->timed_out)
		fire(self, EVENT_TIMEOUT);
}

void control_record(control *self, const EXCEPINFO *info, const WCHAR *line_text, LONG line, LONG column)
{
	script_error *const error = self->error;
	const HRESULT code = info->scode ? info->scode : sr_error(info->wCode);
	error_Clear(sr_dispatch(error));
	self->recorded = code;
	error->number = HRESULT_FACILITY(code) == FACILITY_CONTROL ? HRESULT_CODE(code) : code;
	error->source = SysAllocString(info->bstrSource);
	error->description = SysAllocString(info->bstrDescription);
	error->help_file = SysAllocString(info->bstrHelpFile);
	error->help_context = info->dwHelpContext;
	error->text = SysAllocString(line_text);
	error->line = line;
	error->column = column;
	fire(self, EVENT_ERROR);
}

HRESULT control_failure(control *self, HRESULT hr)
{
	const script_error *const error = self->error;
	/* The event may have cleared the error; its number stays the caller's. */
	if (FAILED(self->recorded))
		return msc_failure(self->recorded, error->source, error->description);
	return hr;
}

/* Modules. */

static HRESULT ready(const control *self)
{
	return self->count ? S_OK : msc_refuse(E_FAIL, L"The operation could not be completed because the script engine has not been initialized to a valid language.");
}

static void close_modules(control *self)
{
	AcquireSRWLockExclusive(&self->lock);
	module **const items = self->items;
	const UINT count = self->count;
	self->items = NULL;
	self->count = 0;
	ReleaseSRWLockExclusive(&self->lock);
	for (UINT place = count; place--;) {
		module_close(items[place]);
		IDispatch_Release(module_dispatch(items[place]));
	}
	sr_free(items);
}

static void drop_objects(control *self)
{
	program_object *const objects = self->objects;
	const UINT count = self->object_count;
	self->objects = NULL;
	self->object_count = 0;
	for (UINT place = 0; place < count; place++) {
		IDispatch_Release(objects[place].object);
		sr_free(objects[place].name);
	}
	sr_free(objects);
}

static HRESULT add_module(control *self, const WCHAR *name, IDispatch *object, module **out)
{
	const HRESULT hr = module_new(self, name, object, out);
	if (FAILED(hr))
		return hr;
	AcquireSRWLockExclusive(&self->lock);
	self->items = sr_grow(self->items, (self->count + 1) * sizeof(module *));
	self->items[self->count++] = *out;
	ReleaseSRWLockExclusive(&self->lock);
	return S_OK;
}

static HRESULT restart(control *self)
{
	module *first;
	error_Clear(sr_dispatch(self->error));
	close_modules(self);
	drop_objects(self);
	self->state = SCRIPTSTATE_INITIALIZED;
	return self->language ? add_module(self, L"Global", NULL, &first) : S_OK;
}

/* Modules and the program's objects share their names. */
static HRESULT name_is_free(const control *self, const WCHAR *name)
{
	BOOL taken = FALSE;
	for (UINT place = 0; place < self->count && !taken; place++)
		taken = !lstrcmpiW(module_name(self->items[place]), name);
	for (UINT place = 0; place < self->object_count && !taken; place++)
		taken = !lstrcmpiW(self->objects[place].name, name);
	return taken ? msc_refuse(E_INVALIDARG, L"An object with the given name has already been added.") : S_OK;
}

static modules *modules_impl(IDispatch *iface) { return CONTAINING_RECORD(iface, modules, base.base.IDispatch_iface); }
static const WCHAR *module_named(void *list, UINT place) { return module_name(((control *)list)->items[place]); }

static HRESULT module_at(IDispatch *iface, UINT place, IDispatch **out)
{
	*out = module_dispatch(modules_impl(iface)->owner->items[place]);
	IDispatch_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI modules_get__NewEnum(IDispatch *iface, IUnknown **out)
{
	return msc_enum(iface, modules_impl(iface)->owner->count, module_at, out);
}

static HRESULT WINAPI modules_get_Item(IDispatch *iface, VARIANT index, IDispatch **out)
{
	control *const owner = modules_impl(iface)->owner;
	UINT place;
	*out = NULL;
	const HRESULT hr = msc_which(&index, owner->count, module_named, owner, &place);
	return FAILED(hr) ? hr : module_at(iface, place, out);
}

static HRESULT WINAPI modules_get_Count(IDispatch *iface, LONG *out)
{
	*out = (LONG)modules_impl(iface)->owner->count;
	return S_OK;
}

static HRESULT WINAPI modules_Add(IDispatch *iface, BSTR name, VARIANT *object, IDispatch **out)
{
	control *const owner = modules_impl(iface)->owner;
	IDispatch *own = NULL;
	module *made;
	*out = NULL;
	HRESULT hr = ready(owner);
	if (SUCCEEDED(hr))
		hr = name_is_free(owner, name ? name : L"");
	if (FAILED(hr))
		return hr;
	while (object && V_VT(object) == (VT_BYREF | VT_VARIANT))
		object = V_VARIANTREF(object);
	if (object && V_VT(object) == VT_DISPATCH)
		own = V_DISPATCH(object);
	else if (object && V_VT(object) == (VT_BYREF | VT_DISPATCH))
		own = *V_DISPATCHREF(object);
	else if (object && V_VT(object) != VT_ERROR && V_VT(object) != VT_EMPTY)
		return DISP_E_TYPEMISMATCH;
	hr = add_module(owner, name ? name : L"", own, &made);
	if (FAILED(hr))
		return hr;
	*out = module_dispatch(made);
	IDispatch_AddRef(*out);
	return S_OK;
}

static const modules_methods modules_vtbl = {
	MSC_DISPATCH_METHODS, modules_get__NewEnum, modules_get_Item, modules_get_Count, modules_Add,
};

enum { MODULES_COUNT = 1, MODULES_ADD };

static const sr_member modules_members[] = {
	{ L"Item", DISPID_VALUE, 1 }, { L"Count", MODULES_COUNT, 0 }, { L"Add", MODULES_ADD, 2 }, { L"_NewEnum", DISPID_NEWENUM, 0 }, { NULL },
};

static HRESULT modules_invoke(sr_object *self, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result)
{
	IDispatch *const iface = &self->IDispatch_iface;
	VARIANT *const first = sr_arg(params, flags, 0);
	IDispatch *item;
	HRESULT hr;
	if (sr_is_put(flags))
		return DISP_E_MEMBERNOTFOUND;
	switch (id) {
	case DISPID_VALUE:
		if (!first)
			return DISP_E_PARAMNOTOPTIONAL;
		hr = modules_get_Item(iface, *first, &item);
		return FAILED(hr) ? told(self, hr) : sr_return_object(result, item);
	case MODULES_COUNT:
		return sr_return_long(result, (LONG)((modules *)self)->owner->count);
	case MODULES_ADD: {
		BSTR name;
		if (!first)
			return DISP_E_PARAMNOTOPTIONAL;
		hr = sr_text(first, &name);
		if (FAILED(hr))
			return hr;
		hr = modules_Add(iface, name, sr_arg(params, flags, 1), &item);
		SysFreeString(name);
		return FAILED(hr) ? told(self, hr) : sr_return_object(result, item);
	}
	case DISPID_NEWENUM:
		if (!result)
			return S_OK;
		V_VT(result) = VT_UNKNOWN;
		return told(self, modules_get__NewEnum(iface, &V_UNKNOWN(result)));
	}
	return DISP_E_MEMBERNOTFOUND;
}

static void modules_destroy(sr_object *self) { IDispatch_Release(sr_dispatch(((modules *)self)->owner)); }

static const sr_class modules_class = {modules_members, modules_invoke, modules_destroy, L"IScriptModuleCollection", &modules_vtbl, &IID_IScriptModuleCollection};

/* IScriptControl. */

static HRESULT WINAPI control_get_Language(IDispatch *iface, BSTR *out) { return msc_text(control_impl(iface)->language, out); }

static HRESULT WINAPI control_put_Language(IDispatch *iface, BSTR language)
{
	control *const self = control_impl(iface);
	CLSID engine;
	IActiveScript *script = NULL;
	const BOOL none = !language || !*language;
	/* A language nobody has leaves the control as it was. */
	if (!none) {
		if (SUCCEEDED(CLSIDFromProgID(language, &engine)))
			CoCreateInstance(&engine, NULL, CLSCTX_INPROC_SERVER, &IID_IActiveScript, (void **)&script);
		if (!script)
			return msc_refuse(sr_error(INVALID_VALUE), L"A script engine for the specified language can not be created.");
		IActiveScript_Release(script);
		self->engine = engine;
	}
	sr_free(self->language);
	self->language = none ? NULL : sr_copy(language);
	return restart(self);
}

static HRESULT WINAPI control_get_State(IDispatch *iface, LONG *out)
{
	const control *const self = control_impl(iface);
	*out = self->state == SCRIPTSTATE_CONNECTED;
	return ready(self);
}

static HRESULT WINAPI control_put_State(IDispatch *iface, LONG state)
{
	control *const self = control_impl(iface);
	HRESULT hr = ready(self);
	if (FAILED(hr))
		return hr;
	if (state != 0 && state != 1)
		return sr_error(INVALID_VALUE);
	const SCRIPTSTATE wanted = state ? SCRIPTSTATE_CONNECTED : SCRIPTSTATE_INITIALIZED;
	if (wanted == self->state)
		return S_OK;
	self->state = wanted;
	for (UINT place = 0; place < self->count && SUCCEEDED(hr); place++)
		hr = module_set_state(self->items[place], wanted);
	return hr;
}

static HRESULT WINAPI control_put_SitehWnd(IDispatch *iface, LONG window)
{
	HWND const given = (HWND)(LONG_PTR)window;
	if (given && !IsWindow(given))
		return sr_error(INVALID_VALUE);
	control_impl(iface)->window = given;
	return S_OK;
}

static HRESULT WINAPI control_get_SitehWnd(IDispatch *iface, LONG *out)
{
	*out = (LONG)(LONG_PTR)control_impl(iface)->window;
	return S_OK;
}

static HRESULT WINAPI control_get_Timeout(IDispatch *iface, LONG *out)
{
	*out = control_impl(iface)->timeout;
	return S_OK;
}

static HRESULT WINAPI control_put_Timeout(IDispatch *iface, LONG milliseconds)
{
	if (milliseconds < NO_TIMEOUT)
		return msc_refuse(sr_error(INVALID_VALUE), L"The timeout value must be greater than or equal to 0.");
	control_impl(iface)->timeout = milliseconds;
	return S_OK;
}

static HRESULT WINAPI control_get_AllowUI(IDispatch *iface, VARIANT_BOOL *out)
{
	*out = control_impl(iface)->allow_ui ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI control_put_AllowUI(IDispatch *iface, VARIANT_BOOL allowed)
{
	control_impl(iface)->allow_ui = allowed != VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI control_get_UseSafeSubset(IDispatch *iface, VARIANT_BOOL *out)
{
	*out = control_impl(iface)->safe_subset ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

/* The engines are told when they are made, so those there are start again. */
static HRESULT WINAPI control_put_UseSafeSubset(IDispatch *iface, VARIANT_BOOL safe)
{
	control *const self = control_impl(iface);
	const BOOL wanted = safe != VARIANT_FALSE;
	if (wanted == self->safe_subset)
		return S_OK;
	self->safe_subset = wanted;
	return restart(self);
}

static HRESULT WINAPI control_get_Modules(IDispatch *iface, IDispatch **out)
{
	control *const self = control_impl(iface);
	*out = NULL;
	const HRESULT hr = ready(self);
	if (FAILED(hr))
		return hr;
	modules *const list = sr_object_new(&modules_class, sizeof(modules));
	list->owner = self;
	IDispatch_AddRef(iface);
	*out = sr_dispatch(list);
	return S_OK;
}

static HRESULT WINAPI control_get_Error(IDispatch *iface, IDispatch **out)
{
	*out = sr_dispatch(control_impl(iface)->error);
	IDispatch_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI control_get_CodeObject(IDispatch *iface, IDispatch **out)
{
	control *const self = control_impl(iface);
	*out = NULL;
	const HRESULT hr = ready(self);
	return FAILED(hr) ? hr : module_code_object(self->items[0], out);
}

static HRESULT WINAPI control_get_Procedures(IDispatch *iface, IDispatch **out)
{
	control *const self = control_impl(iface);
	*out = NULL;
	const HRESULT hr = ready(self);
	return FAILED(hr) ? hr : module_procedures(self->items[0], out);
}

static HRESULT WINAPI control_AboutBox(IDispatch *iface)
{
	MessageBoxW(control_impl(iface)->window, L"Script Control 1.0\n\nPart of Raven.", L"About Script Control", MB_OK | MB_ICONINFORMATION);
	return S_OK;
}

static HRESULT WINAPI control_AddObject(IDispatch *iface, BSTR name, IDispatch *object, VARIANT_BOOL add_members)
{
	control *const self = control_impl(iface);
	HRESULT hr = ready(self);
	if (FAILED(hr))
		return hr;
	if (!object)
		return msc_refuse(E_INVALIDARG, L"The object cannot be nothing.");
	hr = name_is_free(self, name ? name : L"");
	if (FAILED(hr))
		return hr;
	self->objects = sr_grow(self->objects, (self->object_count + 1) * sizeof(program_object));
	self->objects[self->object_count++] = (program_object){sr_copy(name ? name : L""), object, add_members != VARIANT_FALSE};
	IDispatch_AddRef(object);
	const DWORD flags = SCRIPTITEM_ISVISIBLE | (add_members != VARIANT_FALSE ? SCRIPTITEM_GLOBALMEMBERS : 0);
	for (UINT place = 0; place < self->count && SUCCEEDED(hr); place++)
		hr = module_add_item(self->items[place], name ? name : L"", flags);
	return hr;
}

static HRESULT WINAPI control_Reset(IDispatch *iface)
{
	control *const self = control_impl(iface);
	const HRESULT hr = ready(self);
	return FAILED(hr) ? hr : restart(self);
}

static HRESULT WINAPI control_AddCode(IDispatch *iface, BSTR code)
{
	control *const self = control_impl(iface);
	const HRESULT hr = ready(self);
	return FAILED(hr) ? hr : module_parse(self->items[0], code, SCRIPTTEXT_ISVISIBLE, NULL);
}

static HRESULT WINAPI control_Eval(IDispatch *iface, BSTR expression, VARIANT *out)
{
	control *const self = control_impl(iface);
	const HRESULT hr = ready(self);
	return FAILED(hr) ? hr : module_parse(self->items[0], expression, SCRIPTTEXT_ISEXPRESSION, out);
}

static HRESULT WINAPI control_ExecuteStatement(IDispatch *iface, BSTR statement) { return control_AddCode(iface, statement); }

static HRESULT WINAPI control_Run(IDispatch *iface, BSTR procedure, SAFEARRAY **arguments, VARIANT *out)
{
	control *const self = control_impl(iface);
	const HRESULT hr = ready(self);
	return FAILED(hr) ? hr : module_run(self->items[0], procedure, arguments, out);
}

static const control_methods control_vtbl = {
	MSC_DISPATCH_METHODS, control_get_Language, control_put_Language, control_get_State, control_put_State, control_put_SitehWnd,
	control_get_SitehWnd, control_get_Timeout, control_put_Timeout, control_get_AllowUI, control_put_AllowUI, control_get_UseSafeSubset,
	control_put_UseSafeSubset, control_get_Modules, control_get_Error, control_get_CodeObject, control_get_Procedures, control_AboutBox,
	control_AddObject, control_Reset, control_AddCode, control_Eval, control_ExecuteStatement, control_Run,
};

static const sr_member control_members[] = {
	{ L"Language", CONTROL_LANGUAGE, 0 }, { L"State", CONTROL_STATE, 0 }, { L"SitehWnd", CONTROL_WINDOW, 0 }, { L"Timeout", CONTROL_TIMEOUT, 0 },
	{ L"AllowUI", CONTROL_ALLOW_UI, 0 }, { L"UseSafeSubset", CONTROL_SAFE_SUBSET, 0 }, { L"Modules", CONTROL_MODULES, 0 },
	{ L"Error", CONTROL_ERROR, 0 }, { L"CodeObject", CONTROL_CODE_OBJECT, 0 }, { L"Procedures", CONTROL_PROCEDURES, 0 },
	{ L"_AboutBox", CONTROL_ABOUT, 0 }, { L"AddObject", CONTROL_ADD_OBJECT, 3 }, { L"Reset", CONTROL_RESET, 0 },
	{ L"AddCode", CONTROL_ADD_CODE, 1 }, { L"Eval", CONTROL_EVAL, 1 }, { L"ExecuteStatement", CONTROL_EXECUTE, 1 }, { L"Run", CONTROL_RUN, 255 },
	{ NULL },
};

static HRESULT set_property(control *self, DISPID id, VARIANT *value)
{
	IDispatch *const iface = sr_dispatch(self);
	BSTR text;
	LONG number;
	BOOL flag;
	HRESULT hr;
	switch (id) {
	case CONTROL_LANGUAGE:
		hr = sr_text(value, &text);
		if (FAILED(hr))
			return hr;
		hr = control_put_Language(iface, text);
		SysFreeString(text);
		return told(&self->base.base, hr);
	case CONTROL_STATE:
	case CONTROL_WINDOW:
	case CONTROL_TIMEOUT:
		hr = sr_long(value, &number);
		if (FAILED(hr))
			return hr;
		return told(&self->base.base, id == CONTROL_STATE ? control_put_State(iface, number) :
			id == CONTROL_WINDOW ? control_put_SitehWnd(iface, number) : control_put_Timeout(iface, number));
	case CONTROL_ALLOW_UI:
	case CONTROL_SAFE_SUBSET:
		hr = sr_bool(value, &flag);
		if (FAILED(hr))
			return hr;
		return told(&self->base.base, id == CONTROL_ALLOW_UI ? control_put_AllowUI(iface, flag ? VARIANT_TRUE : VARIANT_FALSE) :
			control_put_UseSafeSubset(iface, flag ? VARIANT_TRUE : VARIANT_FALSE));
	}
	return DISP_E_MEMBERNOTFOUND;
}

static HRESULT add_object(control *self, WORD flags, DISPPARAMS *params)
{
	VARIANT *const object = sr_arg(params, flags, 1);
	IDispatch *given = NULL;
	BSTR name;
	BOOL members;
	if (!sr_arg(params, flags, 0) || !object)
		return DISP_E_PARAMNOTOPTIONAL;
	if (V_VT(object) == VT_DISPATCH)
		given = V_DISPATCH(object);
	else if (V_VT(object) == (VT_BYREF | VT_DISPATCH))
		given = *V_DISPATCHREF(object);
	else
		return DISP_E_TYPEMISMATCH;
	HRESULT hr = sr_bool_or(sr_arg(params, flags, 2), FALSE, &members);
	if (SUCCEEDED(hr))
		hr = sr_text(sr_arg(params, flags, 0), &name);
	if (FAILED(hr))
		return hr;
	hr = control_AddObject(sr_dispatch(self), name, given, members ? VARIANT_TRUE : VARIANT_FALSE);
	SysFreeString(name);
	return told(&self->base.base, hr);
}

static HRESULT control_invoke(sr_object *object, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result)
{
	control *const self = (control *)object;
	IDispatch *const iface = &object->IDispatch_iface;
	IDispatch *made = NULL;
	LONG number;
	HRESULT hr;
	if (sr_is_put(flags))
		return set_property(self, id, sr_put_value(params));
	switch (id) {
	case CONTROL_LANGUAGE:
		return sr_return_text(result, self->language);
	case CONTROL_STATE:
		hr = control_get_State(iface, &number);
		return FAILED(hr) ? told(object, hr) : sr_return_long(result, number);
	case CONTROL_WINDOW:
		return sr_return_long(result, (LONG)(LONG_PTR)self->window);
	case CONTROL_TIMEOUT:
		return sr_return_long(result, self->timeout);
	case CONTROL_ALLOW_UI:
		return sr_return_bool(result, self->allow_ui);
	case CONTROL_SAFE_SUBSET:
		return sr_return_bool(result, self->safe_subset);
	case CONTROL_MODULES:
	case CONTROL_ERROR:
	case CONTROL_CODE_OBJECT:
	case CONTROL_PROCEDURES:
		hr = id == CONTROL_MODULES ? control_get_Modules(iface, &made) : id == CONTROL_ERROR ? control_get_Error(iface, &made) :
			id == CONTROL_CODE_OBJECT ? control_get_CodeObject(iface, &made) : control_get_Procedures(iface, &made);
		return FAILED(hr) ? told(object, hr) : sr_return_object(result, made);
	case CONTROL_ABOUT:
		return control_AboutBox(iface);
	case CONTROL_ADD_OBJECT:
		return add_object(self, flags, params);
	case CONTROL_RESET:
		return told(object, control_Reset(iface));
	case CONTROL_ADD_CODE:
	case CONTROL_EVAL:
	case CONTROL_EXECUTE:
	case CONTROL_RUN:
		hr = ready(self);
		return FAILED(hr) ? told(object, hr) : module_invoke_code(object, self->items[0], id, flags, params, result);
	}
	return DISP_E_MEMBERNOTFOUND;
}

/* The one connection point, for the events. */

static HRESULT control_query(sr_object *object, REFIID riid, void **out)
{
	control *const self = (control *)object;
	if (!IsEqualIID(riid, &IID_IConnectionPointContainer))
		return S_FALSE;
	*out = &self->IConnectionPointContainer_iface;
	IDispatch_AddRef(sr_dispatch(self));
	return S_OK;
}

static HRESULT WINAPI container_QueryInterface(IConnectionPointContainer *iface, REFIID riid, void **out)
{
	return IDispatch_QueryInterface(sr_dispatch(container_impl(iface)), riid, out);
}

static ULONG WINAPI container_AddRef(IConnectionPointContainer *iface) { return IDispatch_AddRef(sr_dispatch(container_impl(iface))); }
static ULONG WINAPI container_Release(IConnectionPointContainer *iface) { return IDispatch_Release(sr_dispatch(container_impl(iface))); }

static HRESULT WINAPI container_FindConnectionPoint(IConnectionPointContainer *iface, REFIID riid, IConnectionPoint **out)
{
	*out = NULL;
	if (!IsEqualIID(riid, &DIID_DScriptControlSource))
		return CONNECT_E_NOCONNECTION;
	*out = &container_impl(iface)->IConnectionPoint_iface;
	IConnectionPoint_AddRef(*out);
	return S_OK;
}

/* The enumerator over the one point. */
typedef struct {
	IEnumConnectionPoints IEnumConnectionPoints_iface;
	LONG refs;
	IConnectionPoint *point;
	BOOL past;
} points;

static points *points_impl(IEnumConnectionPoints *iface) { return CONTAINING_RECORD(iface, points, IEnumConnectionPoints_iface); }
static HRESULT points_new(IConnectionPoint *point, BOOL past, IEnumConnectionPoints **out);

static HRESULT WINAPI points_QueryInterface(IEnumConnectionPoints *iface, REFIID riid, void **out)
{
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IEnumConnectionPoints) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumConnectionPoints_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI points_AddRef(IEnumConnectionPoints *iface) { return InterlockedIncrement(&points_impl(iface)->refs); }

static ULONG WINAPI points_Release(IEnumConnectionPoints *iface)
{
	points *const self = points_impl(iface);
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		IConnectionPoint_Release(self->point);
		sr_free(self);
	}
	return refs;
}

static HRESULT WINAPI points_Next(IEnumConnectionPoints *iface, ULONG count, IConnectionPoint **items, ULONG *fetched)
{
	points *const self = points_impl(iface);
	const ULONG got = count && !self->past;
	if (got) {
		items[0] = self->point;
		IConnectionPoint_AddRef(items[0]);
		self->past = TRUE;
	}
	if (fetched)
		*fetched = got;
	return got == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI points_Skip(IEnumConnectionPoints *iface, ULONG count)
{
	points *const self = points_impl(iface);
	const ULONG left = !self->past;
	if (count)
		self->past = TRUE;
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI points_Reset(IEnumConnectionPoints *iface)
{
	points_impl(iface)->past = FALSE;
	return S_OK;
}

static HRESULT WINAPI points_Clone(IEnumConnectionPoints *iface, IEnumConnectionPoints **out)
{
	return points_new(points_impl(iface)->point, points_impl(iface)->past, out);
}

static IEnumConnectionPointsVtbl points_vtbl = {
	points_QueryInterface, points_AddRef, points_Release, points_Next, points_Skip, points_Reset, points_Clone,
};

static HRESULT points_new(IConnectionPoint *point, BOOL past, IEnumConnectionPoints **out)
{
	points *const self = sr_alloc(sizeof(points));
	self->IEnumConnectionPoints_iface.lpVtbl = &points_vtbl;
	self->refs = 1;
	self->point = point;
	self->past = past;
	IConnectionPoint_AddRef(point);
	*out = &self->IEnumConnectionPoints_iface;
	return S_OK;
}

static HRESULT WINAPI container_EnumConnectionPoints(IConnectionPointContainer *iface, IEnumConnectionPoints **out)
{
	return points_new(&container_impl(iface)->IConnectionPoint_iface, FALSE, out);
}

static IConnectionPointContainerVtbl container_vtbl = {
	container_QueryInterface, container_AddRef, container_Release, container_EnumConnectionPoints, container_FindConnectionPoint,
};

static HRESULT WINAPI point_QueryInterface(IConnectionPoint *iface, REFIID riid, void **out)
{
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IConnectionPoint) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IConnectionPoint_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI point_AddRef(IConnectionPoint *iface) { return IDispatch_AddRef(sr_dispatch(point_impl(iface))); }
static ULONG WINAPI point_Release(IConnectionPoint *iface) { return IDispatch_Release(sr_dispatch(point_impl(iface))); }

static HRESULT WINAPI point_GetConnectionInterface(IConnectionPoint *iface, IID *out)
{
	*out = DIID_DScriptControlSource;
	return S_OK;
}

static HRESULT WINAPI point_GetConnectionPointContainer(IConnectionPoint *iface, IConnectionPointContainer **out)
{
	*out = &point_impl(iface)->IConnectionPointContainer_iface;
	IConnectionPointContainer_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI point_Advise(IConnectionPoint *iface, IUnknown *given, DWORD *cookie)
{
	control *const self = point_impl(iface);
	IDispatch *sink;
	*cookie = 0;
	if (FAILED(IUnknown_QueryInterface(given, &DIID_DScriptControlSource, (void **)&sink)) &&
		FAILED(IUnknown_QueryInterface(given, &IID_IDispatch, (void **)&sink)))
		return CONNECT_E_CANNOTCONNECT;
	self->connections = sr_grow(self->connections, (self->connection_count + 1) * sizeof(connection));
	*cookie = ++self->last_cookie;
	self->connections[self->connection_count++] = (connection){sink, *cookie};
	return S_OK;
}

static HRESULT WINAPI point_Unadvise(IConnectionPoint *iface, DWORD cookie)
{
	control *const self = point_impl(iface);
	for (UINT place = 0; place < self->connection_count; place++)
		if (self->connections[place].cookie == cookie) {
			IDispatch *const sink = self->connections[place].sink;
			self->connections[place] = self->connections[--self->connection_count];
			IDispatch_Release(sink);
			return S_OK;
		}
	return CONNECT_E_NOCONNECTION;
}

static HRESULT WINAPI point_EnumConnections(IConnectionPoint *iface, IEnumConnections **out)
{
	*out = NULL;
	return E_NOTIMPL;
}

static IConnectionPointVtbl point_vtbl = {
	point_QueryInterface, point_AddRef, point_Release, point_GetConnectionInterface, point_GetConnectionPointContainer, point_Advise,
	point_Unadvise, point_EnumConnections,
};

static void control_destroy(sr_object *object)
{
	control *const self = (control *)object;
	/* Closing an engine lets go of the program's objects, which may look at the control once more. */
	object->refs = 1;
	close_modules(self);
	drop_objects(self);
	for (UINT place = 0; place < self->connection_count; place++)
		IDispatch_Release(self->connections[place].sink);
	sr_free(self->connections);
	IDispatch_Release(sr_dispatch(self->error));
	sr_free(self->language);
}

static const sr_class control_class = {control_members, control_invoke, control_destroy, L"IScriptControl", &control_vtbl, &IID_IScriptControl, control_query};

IDispatch *control_new(void)
{
	control *const self = sr_object_new(&control_class, sizeof(control));
	self->IConnectionPointContainer_iface.lpVtbl = &container_vtbl;
	self->IConnectionPoint_iface.lpVtbl = &point_vtbl;
	self->state = SCRIPTSTATE_INITIALIZED;
	self->timeout = DEFAULT_TIMEOUT;
	self->allow_ui = TRUE;
	self->error = sr_object_new(&error_class, sizeof(script_error));
	return sr_dispatch(self);
}
