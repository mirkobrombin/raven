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
