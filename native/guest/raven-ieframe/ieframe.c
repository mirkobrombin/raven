/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven browser control component: the WebBrowser control of ieframe, which Windows Forms, WPF and other hosts embed as an ActiveX control.
 *
 * The control activates in place in the window of its host, keeps its position and settings, takes navigations and tells the host's
 * sinks about them as the control does on Windows: BeforeNavigate2, which may cancel, NavigateComplete2 when the document is there and
 * DocumentComplete when it is there whole. Pages are documents of the HTML component, which hosts reach through Document. When the
 * runtime brings a page engine, addresses of the web are fetched and drawn by it instead; such a page has no document, and the object the
 * site offers through IDocHostUIHandler is its window.external. */
#include "browser.h"
#include <isguids.h>

static const CLSID browser_class = {0x8856f961, 0x340a, 0x11d0, {0xa9, 0x6b, 0x00, 0xc0, 0x4f, 0xd7, 0x05, 0xa2}};
static const IID unknown_iid = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID factory_iid = {0x00000001, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID dispatch_iid = {0x00020400, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID web_browser_iid = {0xeab22ac1, 0x30c1, 0x11cf, {0xa7, 0xeb, 0x00, 0x00, 0xc0, 0x5b, 0xae, 0x0b}};
static const IID web_browser_app_iid = {0x0002df05, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID web_browser2_iid = {0xd30c1661, 0xcdaf, 0x11d0, {0x8a, 0x3e, 0x00, 0xc0, 0x4f, 0xc9, 0xe2, 0x6e}};
static const IID ole_object_iid = {0x00000112, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID ole_window_iid = {0x00000114, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID in_place_object_iid = {0x00000113, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID in_place_active_iid = {0x00000117, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID in_place_site_iid = {0x00000119, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID ole_control_iid = {0xb196b288, 0xbab4, 0x101a, {0xb6, 0x9c, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07}};
static const IID point_container_iid = {0xb196b284, 0xbab4, 0x101a, {0xb6, 0x9c, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07}};
static const IID point_iid = {0xb196b286, 0xbab4, 0x101a, {0xb6, 0x9c, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07}};
static const IID persist_iid = {0x0000010c, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID persist_stream_init_iid = {0x7fd52380, 0x4e07, 0x101b, {0xae, 0x2d, 0x08, 0x00, 0x2b, 0x2e, 0xc7, 0x13}};
static const IID events2_iid = {0x34a715a0, 0x6587, 0x11d0, {0x92, 0x4a, 0x00, 0x20, 0xaf, 0xc7, 0xac, 0x4d}};
static const IID null_iid = {0};
static const IID host_handler_iid = {0xbd3f23c0, 0xd43e, 0x11cf, {0x89, 0x3b, 0x00, 0xaa, 0x00, 0xbd, 0xce, 0x1a}};

#define NAVIGATED (WM_APP + 0x51)

LONG locks;
HINSTANCE module;

__declspec(dllimport) void WINAPI RavenTrace(const char *text);

/* What callers ask for and the control does not have goes to the runtime's trace, which names what hosts expect. */
static void trace_guid(const char *what, REFGUID guid)
{
	char text[96];
	wsprintfA(text, "ieframe: %s {%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", what, guid->Data1, guid->Data2, guid->Data3, guid->Data4[0],
		guid->Data4[1], guid->Data4[2], guid->Data4[3], guid->Data4[4], guid->Data4[5], guid->Data4[6], guid->Data4[7]);
	RavenTrace(text);
}

static browser *from_browser(IWebBrowser2 *iface)
{
	return CONTAINING_RECORD(iface, browser, IWebBrowser2_iface);
}

static browser *from_object(IOleObject *iface)
{
	return CONTAINING_RECORD(iface, browser, IOleObject_iface);
}

static browser *from_in_place(IOleInPlaceObject *iface)
{
	return CONTAINING_RECORD(iface, browser, IOleInPlaceObject_iface);
}

static browser *from_active(IOleInPlaceActiveObject *iface)
{
	return CONTAINING_RECORD(iface, browser, IOleInPlaceActiveObject_iface);
}

static browser *from_control(IOleControl *iface)
{
	return CONTAINING_RECORD(iface, browser, IOleControl_iface);
}

static browser *from_container(IConnectionPointContainer *iface)
{
	return CONTAINING_RECORD(iface, browser, IConnectionPointContainer_iface);
}

static event_point *from_point(IConnectionPoint *iface)
{
	return CONTAINING_RECORD(iface, event_point, IConnectionPoint_iface);
}

static browser *from_persist(IPersistStreamInit *iface)
{
	return CONTAINING_RECORD(iface, browser, IPersistStreamInit_iface);
}

static browser *from_bag(IPersistPropertyBag *iface)
{
	return CONTAINING_RECORD(iface, browser, IPersistPropertyBag_iface);
}

static browser *from_target(IOleCommandTarget *iface)
{
	return CONTAINING_RECORD(iface, browser, IOleCommandTarget_iface);
}

static browser *from_services(IServiceProvider *iface)
{
	return CONTAINING_RECORD(iface, browser, IServiceProvider_iface);
}

static browser *from_class_info(IProvideClassInfo2 *iface)
{
	return CONTAINING_RECORD(iface, browser, IProvideClassInfo2_iface);
}

static browser *from_view(IViewObject2 *iface)
{
	return CONTAINING_RECORD(iface, browser, IViewObject2_iface);
}

static void fire_at(browser *control, int which, DISPID event, VARIANT *arguments, UINT count)
{
	DISPPARAMS parameters = {arguments, NULL, count, 0};
	IWebBrowser2_AddRef(&control->IWebBrowser2_iface);
	for (int i = 0; i < SINKS; i++) {
		IDispatch *sink = (IDispatch *)control->points[which].sinks[i];
		if (!sink)
			continue;
		IDispatch_AddRef(sink);
		IDispatch_Invoke(sink, event, &null_iid, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &parameters, NULL, NULL, NULL);
		IDispatch_Release(sink);
	}
	IWebBrowser2_Release(&control->IWebBrowser2_iface);
}

void fire(browser *control, DISPID event, VARIANT *arguments, UINT count)
{
	fire_at(control, POINT_EVENTS2, event, arguments, count);
}

/* The events both sets have, by the same number and with the same arguments. */
static void fire_both(browser *control, DISPID event, VARIANT *arguments, UINT count)
{
	fire_at(control, POINT_EVENTS2, event, arguments, count);
	fire_at(control, POINT_EVENTS, event, arguments, count);
}

void property_changed(browser *control, DISPID property)
{
	IWebBrowser2_AddRef(&control->IWebBrowser2_iface);
	for (int i = 0; i < SINKS; i++) {
		IPropertyNotifySink *sink = (IPropertyNotifySink *)control->points[POINT_PROPERTIES].sinks[i];
		if (!sink)
			continue;
		IPropertyNotifySink_AddRef(sink);
		IPropertyNotifySink_OnChanged(sink, property);
		IPropertyNotifySink_Release(sink);
	}
	IWebBrowser2_Release(&control->IWebBrowser2_iface);
}

HRESULT host_interface(browser *control, REFIID iid, void **out)
{
	*out = NULL;
	return control->site ? IOleClientSite_QueryInterface(control->site, iid, out) : E_NOINTERFACE;
}

static void fire_text(browser *control, DISPID event, BSTR text)
{
	VARIANT argument;
	V_VT(&argument) = VT_BSTR;
	V_BSTR(&argument) = text;
	fire_both(control, event, &argument, 1);
}

/* NavigateComplete2 and DocumentComplete both take the control and the address it reached; the older set knows only the first. */
static void fire_reached(browser *control, DISPID event)
{
	VARIANT address, arguments[2];
	V_VT(&address) = VT_BSTR;
	V_BSTR(&address) = control->location;
	V_VT(&arguments[0]) = VT_BYREF | VT_VARIANT;
	V_VARIANTREF(&arguments[0]) = &address;
	V_VT(&arguments[1]) = VT_DISPATCH;
	V_DISPATCH(&arguments[1]) = (IDispatch *)&control->IWebBrowser2_iface;
	fire(control, event, arguments, 2);
	if (event == DISPID_NAVIGATECOMPLETE2)
		fire_at(control, POINT_EVENTS, DISPID_NAVIGATECOMPLETE, &address, 1);
}

static void fire_moves(browser *control)
{
	const BOOL can[2] = {control->visited_at + 1 < control->visited_count, control->visited_at > 0};
	const LONG commands[2] = {CSC_NAVIGATEFORWARD, CSC_NAVIGATEBACK};
	for (int i = 0; i < 2; i++) {
		VARIANT arguments[2];
		V_VT(&arguments[0]) = VT_BOOL;
		V_BOOL(&arguments[0]) = can[i] ? VARIANT_TRUE : VARIANT_FALSE;
		V_VT(&arguments[1]) = VT_I4;
		V_I4(&arguments[1]) = commands[i];
		fire_both(control, DISPID_COMMANDSTATECHANGE, arguments, 2);
	}
}

void set_title(browser *control, const WCHAR *title)
{
	BSTR copy = SysAllocString(title);
	SysFreeString(control->title);
	control->title = copy;
	if (copy)
		fire_text(control, DISPID_TITLECHANGE, copy);
}

void set_status(browser *control, const WCHAR *text)
{
	BSTR copy = SysAllocString(text ? text : L"");
	if (!copy)
		return;
	SysFreeString(control->status_text);
	control->status_text = copy;
	fire_text(control, DISPID_STATUSTEXTCHANGE, copy);
}

void show_progress(browser *control, LONG at, LONG of)
{
	VARIANT arguments[2];
	V_VT(&arguments[0]) = VT_I4;
	V_I4(&arguments[0]) = of;
	V_VT(&arguments[1]) = VT_I4;
	V_I4(&arguments[1]) = at;
	fire_both(control, DISPID_PROGRESSCHANGE, arguments, 2);
}

void announce(browser *control)
{
	if (!control->pending || control->announced)
		return;
	control->announced = TRUE;
	fire_moves(control);
	fire_reached(control, DISPID_NAVIGATECOMPLETE2);
}

void complete(browser *control)
{
	if (!control->pending)
		return;
	IWebBrowser2_AddRef(&control->IWebBrowser2_iface);
	announce(control);
	/* A host may have gone on to another page from the event. */
	if (control->pending && control->announced) {
		control->pending = FALSE;
		show_progress(control, -1, 0);
		fire_both(control, DISPID_DOWNLOADCOMPLETE, NULL, 0);
		property_changed(control, DISPID_READYSTATE);
		if (!control->pending)
			fire_reached(control, DISPID_DOCUMENTCOMPLETE);
	}
	IWebBrowser2_Release(&control->IWebBrowser2_iface);
}

static const VARIANT nothing;

static const VARIANT *given(const VARIANT *value)
{
	while (value && V_VT(value) == (VT_BYREF | VT_VARIANT))
		value = V_VARIANTREF(value);
	return value && V_VT(value) != VT_ERROR ? value : &nothing;
}

/* The navigation is about to begin, and the sinks may cancel it: TRUE when one did. */
static BOOL fire_before(browser *control, BSTR address, const VARIANT *flags, const VARIANT *frame, const VARIANT *data, const VARIANT *headers)
{
	VARIANT url, number, values[3] = {*given(headers), *given(data), *given(frame)}, arguments[7];
	VARIANT_BOOL cancel = VARIANT_FALSE;
	V_VT(&url) = VT_BSTR;
	V_BSTR(&url) = address;
	V_VT(&number) = VT_I4;
	V_I4(&number) = V_VT(given(flags)) == VT_I4 ? V_I4(given(flags)) : 0;
	V_VT(&arguments[0]) = VT_BYREF | VT_BOOL;
	V_BOOLREF(&arguments[0]) = &cancel;
	VARIANT *by_reference[5] = {&values[0], &values[1], &values[2], &number, &url};
	for (int i = 0; i < 5; i++) {
		V_VT(&arguments[i + 1]) = VT_BYREF | VT_VARIANT;
		V_VARIANTREF(&arguments[i + 1]) = by_reference[i];
	}
	V_VT(&arguments[6]) = VT_DISPATCH;
	V_DISPATCH(&arguments[6]) = (IDispatch *)&control->IWebBrowser2_iface;
	fire(control, DISPID_BEFORENAVIGATE2, arguments, 7);
	/* The older set takes the address, the flags, the frame, the body, the headers and the answer, by value. */
	VARIANT older[6] = {values[0], arguments[0], values[1], values[2], number, url};
	fire_at(control, POINT_EVENTS, DISPID_BEFORENAVIGATE, older, 6);
	return cancel != VARIANT_FALSE;
}

static void fire_failed(browser *control, HRESULT status)
{
	VARIANT url, frame, code, arguments[5];
	VARIANT_BOOL cancel = VARIANT_FALSE;
	V_VT(&url) = VT_BSTR;
	V_BSTR(&url) = control->location;
	V_VT(&frame) = VT_EMPTY;
	V_VT(&code) = VT_I4;
	V_I4(&code) = status;
	V_VT(&arguments[0]) = VT_BYREF | VT_BOOL;
	V_BOOLREF(&arguments[0]) = &cancel;
	VARIANT *by_reference[3] = {&code, &frame, &url};
	for (int i = 0; i < 3; i++) {
		V_VT(&arguments[i + 1]) = VT_BYREF | VT_VARIANT;
		V_VARIANTREF(&arguments[i + 1]) = by_reference[i];
	}
	V_VT(&arguments[4]) = VT_DISPATCH;
	V_DISPATCH(&arguments[4]) = (IDispatch *)&control->IWebBrowser2_iface;
	fire(control, DISPID_NAVIGATEERROR, arguments, 5);
}

/* A page asks for a window of its own: the host gives a browser for it or refuses, and otherwise the system's browser opens it. */
static HRESULT open_window(browser *control, BSTR address)
{
	VARIANT arguments[5];
	VARIANT_BOOL cancel = VARIANT_FALSE;
	IDispatch *made = NULL;
	IWebBrowser2 *other;
	V_VT(&arguments[0]) = VT_BSTR;
	V_BSTR(&arguments[0]) = address;
	V_VT(&arguments[1]) = VT_BSTR;
	V_BSTR(&arguments[1]) = control->location;
	V_VT(&arguments[2]) = VT_I4;
	V_I4(&arguments[2]) = 0;
	V_VT(&arguments[3]) = VT_BYREF | VT_BOOL;
	V_BOOLREF(&arguments[3]) = &cancel;
	V_VT(&arguments[4]) = VT_BYREF | VT_DISPATCH;
	V_DISPATCHREF(&arguments[4]) = &made;
	fire(control, DISPID_NEWWINDOW3, arguments, 5);
	if (!cancel && !made)
		fire(control, DISPID_NEWWINDOW2, arguments + 3, 2);
	HRESULT status = S_OK;
	if (!cancel && made && SUCCEEDED(IDispatch_QueryInterface(made, &web_browser2_iid, (void **)&other))) {
		VARIANT url;
		V_VT(&url) = VT_BSTR;
		V_BSTR(&url) = address;
		status = IWebBrowser2_Navigate2(other, &url, NULL, NULL, NULL, NULL);
		IWebBrowser2_Release(other);
	} else if (!cancel) {
		status = (INT_PTR)ShellExecuteW(control->window, L"open", address, NULL, NULL, SW_SHOWNORMAL) > 32 ? S_OK : E_FAIL;
	}
	if (made)
		IDispatch_Release(made);
	return status;
}

static void set_location(browser *control, BSTR text)
{
	SysFreeString(control->location);
	control->location = text;
	control->pending = TRUE;
	control->announced = FALSE;
}

/* The address joins those gone through after the one the control is at, and those that came after are forgotten. */
static void visit(browser *control, const WCHAR *address)
{
	if (control->visited_count && !lstrcmpW(control->visited[control->visited_at], address))
		return;
	const int at = control->visited_count ? control->visited_at + 1 : 0;
	while (control->visited_count > at)
		SysFreeString(control->visited[--control->visited_count]);
	const SIZE_T size = (at + 1) * sizeof(BSTR);
	BSTR *grown = control->visited ? HeapReAlloc(GetProcessHeap(), 0, control->visited, size) : HeapAlloc(GetProcessHeap(), 0, size);
	if (!grown)
		return;
	control->visited = grown;
	if (!(grown[at] = SysAllocString(address)))
		return;
	control->visited_at = at;
	control->visited_count = at + 1;
}

/* An address as the user may write it: a file by its path, a host by its name. */
static BSTR whole_address(const WCHAR *text)
{
	WCHAR made[2084];
	DWORD size = ARRAYSIZE(made);
	while (text && *text == ' ')
		text++;
	if (!text || !*text)
		return SysAllocString(L"about:blank");
	if (((text[0] | 0x20) >= 'a' && (text[0] | 0x20) <= 'z' && text[1] == ':') || (text[0] == '\\' && text[1] == '\\'))
		return SysAllocString(SUCCEEDED(UrlCreateFromPathW(text, made, &size, 0)) ? made : text);
	for (const WCHAR *at = text; *at && *at != '/' && *at != '?' && *at != '#'; at++)
		if (*at == ':' && !(at[1] >= '0' && at[1] <= '9'))
			return SysAllocString(text);
	if (lstrlenW(text) + 8 > (int)ARRAYSIZE(made))
		return SysAllocString(text);
	lstrcpyW(made, L"http://");
	lstrcatW(made, text);
	return SysAllocString(made);
}

static BOOL starts_with(const WCHAR *text, const WCHAR *start)
{
	return !StrCmpNIW(text, start, lstrlenW(start));
}

/* The same page, another place in it. */
static BOOL within_page(const browser *control, const WCHAR *address)
{
	const WCHAR *hash = StrChrW(address, '#');
	const int length = hash ? (int)(hash - address) : 0;
	return hash && control->shown && !control->pending && control->location && StrCSpnW(control->location, L"#") == length &&
		!StrCmpNIW(control->location, address, length);
}

static HRESULT navigate_with(browser *control, const WCHAR *address, const VARIANT *flags, const VARIANT *frame, const VARIANT *data,
	const VARIANT *headers, BOOL visiting)
{
	BSTR text = whole_address(address);
	if (!text)
		return E_OUTOFMEMORY;
	char line[160] = "ieframe: navigate ";
	WideCharToMultiByte(CP_UTF8, 0, text, -1, line + 18, sizeof(line) - 19, NULL, NULL);
	RavenTrace(line);
	HRESULT status = S_OK;
	if (V_VT(given(flags)) == VT_I4 && (V_I4(given(flags)) & (navOpenInNewWindow | navOpenInNewTab | navOpenInBackgroundTab))) {
		status = open_window(control, text);
		SysFreeString(text);
		return status;
	}
	if (starts_with(text, L"javascript:")) {
		status = page_run(control, text + 11) ? S_OK : E_FAIL;
		SysFreeString(text);
		return status;
	}
	if (fire_before(control, text, flags, frame, data, headers)) {
		SysFreeString(text);
		return S_OK;
	}
	const BOOL within = within_page(control, text);
	set_location(control, text);
	if (visiting)
		visit(control, text);
	if (within) {
		page_go(control, text);
		if (!control->window || !PostMessageW(control->window, NAVIGATED, 0, 0))
			complete(control);
		return S_OK;
	}
	fire_both(control, DISPID_DOWNLOADBEGIN, NULL, 0);
	property_changed(control, DISPID_READYSTATE);
	// The runtime's page engine draws the web, and tells the window when it got there.
	control->on_engine = control->window && (starts_with(text, L"http://") || starts_with(text, L"https://")) && engine_navigate(control->window, text);
	if (control->on_engine) {
		page_close(control);
		return S_OK;
	}
	engine_close(control->window);
	const BOOL blank = !lstrcmpiW(text, L"about:blank");
	status = page_load(control, text, given(data), given(headers));
	// The empty page and one that cannot be had finish from the message loop; a control not yet in a window finishes at once.
	if (FAILED(status))
		fire_failed(control, status);
	if ((FAILED(status) || blank) && (!control->window || !PostMessageW(control->window, NAVIGATED, 0, 0)))
		complete(control);
	return S_OK;
}

static HRESULT navigate(browser *control, const WCHAR *address)
{
	return navigate_with(control, address, NULL, NULL, NULL, NULL, TRUE);
}

HRESULT take_keys(browser *control)
{
	if (!control->window || control->ui_active)
		return S_OK;
	control->ui_active = TRUE;
	IOleInPlaceSite_OnUIActivate(control->place);
	if (control->frame)
		IOleInPlaceFrame_SetActiveObject(control->frame, &control->IOleInPlaceActiveObject_iface, NULL);
	return S_OK;
}

void leave_keys(browser *control)
{
	if (!control->ui_active)
		return;
	control->ui_active = FALSE;
	if (control->frame)
		IOleInPlaceFrame_SetActiveObject(control->frame, NULL, NULL);
	IOleInPlaceSite_OnUIDeactivate(control->place, FALSE);
}

/* What the site offers pages as window.external, through IDocHostUIHandler as for Internet Explorer's pages; a reference for the caller. */
typedef struct host_handler host_handler;
typedef struct {
	HRESULT(WINAPI *QueryInterface)(host_handler *self, REFIID iid, void **out);
	ULONG(WINAPI *AddRef)(host_handler *self);
	ULONG(WINAPI *Release)(host_handler *self);
	void *ShowContextMenu, *GetHostInfo, *ShowUI, *HideUI, *UpdateUI, *EnableModeless, *OnDocWindowActivate, *OnFrameWindowActivate,
		*ResizeBorder, *TranslateAccelerator, *GetOptionKeyPath, *GetDropTarget;
	HRESULT(WINAPI *GetExternal)(host_handler *self, IDispatch **out);
} host_handler_vtbl;
struct host_handler {
	const host_handler_vtbl *lpVtbl;
};

static IDispatch *site_external(browser *control)
{
	host_handler *handler = NULL;
	IDispatch *external = NULL;
	if (control->site && SUCCEEDED(IOleClientSite_QueryInterface(control->site, &host_handler_iid, (void **)&handler)) && handler) {
		if (FAILED(handler->lpVtbl->GetExternal(handler, &external)))
			external = NULL;
		handler->lpVtbl->Release(handler);
	}
	if (!external)
		RavenTrace("ieframe: the site offers pages no window.external");
	return external;
}

static LRESULT CALLBACK window_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	browser *control = (browser *)GetWindowLongPtrW(window, GWLP_USERDATA);
	LRESULT result = 0;
	if (control && control->on_engine && engine_message(window, message, wparam, lparam, &result))
		return result;
	if (message == NAVIGATED && control) {
		complete(control);
		return 0;
	}
	if (control && message == WM_SIZE)
		page_move(control);
	if (control && message == WM_SETFOCUS)
		page_show(control, TRUE);
	// The page engine reached an address of its own or the one asked for; a navigation the page started asks the sinks first.
	if (message == ENGINE_REACHED) {
		WCHAR *address = (WCHAR *)lparam;
		BSTR text = control ? SysAllocString(address) : NULL;
		HeapFree(GetProcessHeap(), 0, address);
		if (text) {
			set_location(control, text);
			complete(control);
		}
		return 0;
	}
	if (message == ENGINE_EXTERNAL)
		return control ? (LRESULT)site_external(control) : 0;
	if (message == ENGINE_BEFORE) {
		if (!control)
			return FALSE;
		BSTR text = SysAllocString((const WCHAR *)lparam);
		if (!text)
			return FALSE;
		if (fire_before(control, text, NULL, NULL, NULL, NULL)) {
			SysFreeString(text);
			return TRUE;
		}
		set_location(control, text);
		visit(control, text);
		return FALSE;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static const WCHAR window_class[] = L"Shell Embedding";

static BOOL register_window_class(void)
{
	static LONG registered;
	if (registered)
		return TRUE;
	WNDCLASSEXW description = {sizeof(description)};
	description.style = CS_DBLCLKS;
	description.lpfnWndProc = window_procedure;
	description.hInstance = module;
	description.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	description.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
	description.lpszClassName = window_class;
	if (!RegisterClassExW(&description) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		return FALSE;
	registered = TRUE;
	return TRUE;
}

/* In-place activation as the site leads it: the site agrees, names its window and the control's place in it, and the control's
 * window opens there. */
static HRESULT activate(browser *control, IOleClientSite *site, BOOL ui, HWND container)
{
	if (!control->window) {
		if (!site)
			site = control->site;
		IOleInPlaceSite *place = NULL;
		if (!site || FAILED(IOleClientSite_QueryInterface(site, &in_place_site_iid, (void **)&place)) || !place)
			return E_NOINTERFACE;
		if (IOleInPlaceSite_CanInPlaceActivate(place) != S_OK) {
			IOleInPlaceSite_Release(place);
			return E_FAIL;
		}
		IOleInPlaceSite_OnInPlaceActivate(place);
		HWND parent = NULL;
		IOleInPlaceFrame *frame = NULL;
		IOleInPlaceUIWindow *document = NULL;
		RECT position = {0}, clip = {0};
		OLEINPLACEFRAMEINFO frame_info = {sizeof(frame_info)};
		// The window a verb names holds the control: Windows Forms parks the control's site in a hidden window until the control has a
		// parent, and passes that parent with the verb.
		IOleInPlaceSite_GetWindow(place, &parent);
		if (container && IsWindow(container))
			parent = container;
		if (SUCCEEDED(IOleInPlaceSite_GetWindowContext(place, &frame, &document, &position, &clip, &frame_info)))
			control->position = position;
		if (document)
			IOleInPlaceUIWindow_Release(document);
		if (!register_window_class() || !parent) {
			if (frame)
				IOleInPlaceFrame_Release(frame);
			IOleInPlaceSite_OnInPlaceDeactivate(place);
			IOleInPlaceSite_Release(place);
			return E_FAIL;
		}
		control->window = CreateWindowExW(0, window_class, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, control->position.left,
			control->position.top, control->position.right - control->position.left, control->position.bottom - control->position.top, parent, NULL,
			module, NULL);
		if (!control->window) {
			if (frame)
				IOleInPlaceFrame_Release(frame);
			IOleInPlaceSite_OnInPlaceDeactivate(place);
			IOleInPlaceSite_Release(place);
			return E_FAIL;
		}
		SetWindowLongPtrW(control->window, GWLP_USERDATA, (LONG_PTR)control);
		control->place = place;
		control->frame = frame;
		// A navigation that came before the window goes to the page engine now; a page already read is shown.
		if (control->shown)
			page_show(control, FALSE);
		else if (control->pending && control->location) {
			control->on_engine = engine_navigate(control->window, control->location);
			if (!control->on_engine)
				PostMessageW(control->window, NAVIGATED, 0, 0);
		}
	}
	if (ui) {
		take_keys(control);
		page_show(control, TRUE);
	}
	return S_OK;
}

static void deactivate(browser *control)
{
	if (!control->window)
		return;
	IOleInPlaceSite *place = control->place;
	page_hide(control);
	leave_keys(control);
	if (control->frame)
		IOleInPlaceFrame_Release(control->frame);
	control->frame = NULL;
	engine_close(control->window);
	SetWindowLongPtrW(control->window, GWLP_USERDATA, 0);
	DestroyWindow(control->window);
	control->window = NULL;
	control->place = NULL;
	IOleInPlaceSite_OnInPlaceDeactivate(place);
	IOleInPlaceSite_Release(place);
}

static HRESULT WINAPI browser_query(IWebBrowser2 *iface, REFIID iid, void **out)
{
	browser *control = from_browser(iface);
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &unknown_iid) || IsEqualIID(iid, &dispatch_iid) || IsEqualIID(iid, &web_browser_iid) || IsEqualIID(iid, &web_browser_app_iid) ||
		IsEqualIID(iid, &web_browser2_iid))
		*out = &control->IWebBrowser2_iface;
	else if (IsEqualIID(iid, &ole_object_iid))
		*out = &control->IOleObject_iface;
	else if (IsEqualIID(iid, &ole_window_iid) || IsEqualIID(iid, &in_place_object_iid))
		*out = &control->IOleInPlaceObject_iface;
	else if (IsEqualIID(iid, &in_place_active_iid))
		*out = &control->IOleInPlaceActiveObject_iface;
	else if (IsEqualIID(iid, &ole_control_iid))
		*out = &control->IOleControl_iface;
	else if (IsEqualIID(iid, &point_container_iid))
		*out = &control->IConnectionPointContainer_iface;
	else if (IsEqualIID(iid, &persist_iid) || IsEqualIID(iid, &persist_stream_init_iid))
		*out = &control->IPersistStreamInit_iface;
	else if (IsEqualIID(iid, &IID_IPersistPropertyBag))
		*out = &control->IPersistPropertyBag_iface;
	else if (IsEqualIID(iid, &IID_IOleCommandTarget))
		*out = &control->IOleCommandTarget_iface;
	else if (IsEqualIID(iid, &IID_IServiceProvider))
		*out = &control->IServiceProvider_iface;
	else if (IsEqualIID(iid, &IID_IProvideClassInfo) || IsEqualIID(iid, &IID_IProvideClassInfo2))
		*out = &control->IProvideClassInfo2_iface;
	else if (IsEqualIID(iid, &IID_IViewObject) || IsEqualIID(iid, &IID_IViewObject2))
		*out = &control->IViewObject2_iface;
	else {
		trace_guid("control has no", iid);
		*out = NULL;
		return E_NOINTERFACE;
	}
	IWebBrowser2_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI browser_add_ref(IWebBrowser2 *iface)
{
	return InterlockedIncrement(&from_browser(iface)->refs);
}

static ULONG WINAPI browser_release(IWebBrowser2 *iface)
{
	browser *control = from_browser(iface);
	const LONG refs = InterlockedDecrement(&control->refs);
	if (refs)
		return refs;
	control->refs = 1;
	control->pending = FALSE;
	deactivate(control);
	page_close(control);
	for (int which = 0; which < POINT_COUNT; which++)
		for (int i = 0; i < SINKS; i++)
			if (control->points[which].sinks[i])
				IUnknown_Release(control->points[which].sinks[i]);
	while (control->visited_count)
		SysFreeString(control->visited[--control->visited_count]);
	HeapFree(GetProcessHeap(), 0, control->visited);
	SysFreeString(control->title);
	if (control->site)
		IOleClientSite_Release(control->site);
	SysFreeString(control->location);
	SysFreeString(control->status_text);
	HeapFree(GetProcessHeap(), 0, control);
	InterlockedDecrement(&locks);
	return 0;
}

static HRESULT WINAPI browser_type_info_count(IWebBrowser2 *iface, UINT *count)
{
	if (!count)
		return E_POINTER;
	*count = 0;
	return S_OK;
}

static HRESULT WINAPI browser_type_info(IWebBrowser2 *iface, UINT index, LCID locale, ITypeInfo **out)
{
	if (out)
		*out = NULL;
	return DISP_E_BADINDEX;
}

static HRESULT WINAPI browser_names(IWebBrowser2 *iface, REFIID iid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids)
{
	char text[96] = "ieframe: no member ";
	const HRESULT status = member_ids(names, count, ids);
	if (SUCCEEDED(status))
		return status;
	if (count && names[0])
		WideCharToMultiByte(CP_UTF8, 0, names[0], -1, text + 19, sizeof(text) - 20, NULL, NULL);
	RavenTrace(text);
	return status;
}

static HRESULT WINAPI browser_invoke(IWebBrowser2 *iface, DISPID member, REFIID iid, LCID locale, WORD flags, DISPPARAMS *parameters, VARIANT *result,
	EXCEPINFO *exception, UINT *argument)
{
	return parameters ? member_call(from_browser(iface), member, flags, parameters, result, argument) : E_INVALIDARG;
}

static HRESULT go_by(browser *control, int step)
{
	const int at = control->visited_at + step;
	if (at < 0 || at >= control->visited_count)
		return E_FAIL;
	control->visited_at = at;
	return navigate_with(control, control->visited[at], NULL, NULL, NULL, NULL, FALSE);
}

static HRESULT WINAPI browser_go_back(IWebBrowser2 *iface)
{
	return go_by(from_browser(iface), -1);
}

static HRESULT WINAPI browser_go_forward(IWebBrowser2 *iface)
{
	return go_by(from_browser(iface), 1);
}

static HRESULT WINAPI browser_go_home(IWebBrowser2 *iface)
{
	return navigate(from_browser(iface), L"about:blank");
}

static HRESULT WINAPI browser_go_search(IWebBrowser2 *iface)
{
	return navigate(from_browser(iface), L"about:blank");
}

static HRESULT WINAPI browser_navigate(IWebBrowser2 *iface, BSTR url, VARIANT *flags, VARIANT *frame, VARIANT *data, VARIANT *headers)
{
	return navigate_with(from_browser(iface), url, flags, frame, data, headers, TRUE);
}

/* The page is read again, without the events of a navigation. */
static HRESULT WINAPI browser_refresh(IWebBrowser2 *iface)
{
	browser *control = from_browser(iface);
	IOleCommandTarget *commands;
	if (control->on_engine)
		return engine_navigate(control->window, control->location) ? S_OK : E_FAIL;
	if (FAILED(page_query(control, &IID_IOleCommandTarget, (void **)&commands)))
		return S_OK;
	const HRESULT status = IOleCommandTarget_Exec(commands, NULL, OLECMDID_REFRESH, OLECMDEXECOPT_DODEFAULT, NULL, NULL);
	IOleCommandTarget_Release(commands);
	return status;
}

static HRESULT WINAPI browser_refresh2(IWebBrowser2 *iface, VARIANT *level)
{
	return browser_refresh(iface);
}

static HRESULT WINAPI browser_stop(IWebBrowser2 *iface)
{
	browser *control = from_browser(iface);
	IOleCommandTarget *commands;
	if (SUCCEEDED(page_query(control, &IID_IOleCommandTarget, (void **)&commands))) {
		IOleCommandTarget_Exec(commands, NULL, OLECMDID_STOP, OLECMDEXECOPT_DODEFAULT, NULL, NULL);
		IOleCommandTarget_Release(commands);
	}
	control->pending = FALSE;
	return S_OK;
}

static HRESULT WINAPI browser_application(IWebBrowser2 *iface, IDispatch **out)
{
	if (!out)
		return E_POINTER;
	*out = (IDispatch *)iface;
	IWebBrowser2_AddRef(iface);
	return S_OK;
}

static HRESULT WINAPI browser_parent(IWebBrowser2 *iface, IDispatch **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return S_OK;
}

static HRESULT WINAPI browser_container(IWebBrowser2 *iface, IDispatch **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return S_OK;
}

/* A page the runtime's engine draws has no document to hand out. */
static HRESULT WINAPI browser_document(IWebBrowser2 *iface, IDispatch **out)
{
	if (!out)
		return E_POINTER;
	if (FAILED(page_query(from_browser(iface), &dispatch_iid, (void **)out)))
		RavenTrace("ieframe: no document");
	return S_OK;
}

static HRESULT WINAPI browser_top_level(IWebBrowser2 *iface, VARIANT_BOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = VARIANT_TRUE;
	return S_OK;
}

static HRESULT WINAPI browser_type(IWebBrowser2 *iface, BSTR *out)
{
	if (!out)
		return E_POINTER;
	*out = from_browser(iface)->shown ? SysAllocString(L"HTML Document") : NULL;
	return *out ? S_OK : E_FAIL;
}

static HRESULT WINAPI browser_left(IWebBrowser2 *iface, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = from_browser(iface)->position.left;
	return S_OK;
}

static HRESULT WINAPI browser_top(IWebBrowser2 *iface, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = from_browser(iface)->position.top;
	return S_OK;
}

static HRESULT WINAPI browser_width(IWebBrowser2 *iface, LONG *out)
{
	const browser *control = from_browser(iface);
	if (!out)
		return E_POINTER;
	*out = control->position.right - control->position.left;
	return S_OK;
}

static HRESULT WINAPI browser_height(IWebBrowser2 *iface, LONG *out)
{
	const browser *control = from_browser(iface);
	if (!out)
		return E_POINTER;
	*out = control->position.bottom - control->position.top;
	return S_OK;
}

static void place_window(browser *control)
{
	if (control->window)
		MoveWindow(control->window, control->position.left, control->position.top, control->position.right - control->position.left,
			control->position.bottom - control->position.top, TRUE);
}

static HRESULT WINAPI browser_put_left(IWebBrowser2 *iface, LONG value)
{
	browser *control = from_browser(iface);
	control->position.right += value - control->position.left;
	control->position.left = value;
	place_window(control);
	return S_OK;
}

static HRESULT WINAPI browser_put_top(IWebBrowser2 *iface, LONG value)
{
	browser *control = from_browser(iface);
	control->position.bottom += value - control->position.top;
	control->position.top = value;
	place_window(control);
	return S_OK;
}

static HRESULT WINAPI browser_put_width(IWebBrowser2 *iface, LONG value)
{
	browser *control = from_browser(iface);
	control->position.right = control->position.left + value;
	place_window(control);
	return S_OK;
}

static HRESULT WINAPI browser_put_height(IWebBrowser2 *iface, LONG value)
{
	browser *control = from_browser(iface);
	control->position.bottom = control->position.top + value;
	place_window(control);
	return S_OK;
}

static HRESULT WINAPI browser_location_name(IWebBrowser2 *iface, BSTR *out)
{
	const browser *control = from_browser(iface);
	if (!out)
		return E_POINTER;
	*out = SysAllocString(control->title && *control->title ? control->title : control->location ? control->location : L"");
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI browser_location_url(IWebBrowser2 *iface, BSTR *out)
{
	const browser *control = from_browser(iface);
	if (!out)
		return E_POINTER;
	*out = SysAllocString(control->location ? control->location : L"");
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI browser_busy(IWebBrowser2 *iface, VARIANT_BOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = from_browser(iface)->pending ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI browser_quit(IWebBrowser2 *iface)
{
	return E_FAIL;
}

static HRESULT WINAPI browser_client_to_window(IWebBrowser2 *iface, int *width, int *height)
{
	return S_OK;
}

static HRESULT WINAPI browser_put_property(IWebBrowser2 *iface, BSTR name, VARIANT value)
{
	return S_OK;
}

static HRESULT WINAPI browser_get_property(IWebBrowser2 *iface, BSTR name, VARIANT *value)
{
	if (!value)
		return E_POINTER;
	V_VT(value) = VT_EMPTY;
	return S_OK;
}

static HRESULT WINAPI browser_name(IWebBrowser2 *iface, BSTR *out)
{
	if (!out)
		return E_POINTER;
	*out = SysAllocString(L"Internet Explorer");
	return *out ? S_OK : E_OUTOFMEMORY;
}

/* As on Windows, a control in another program's window has no top-level window of its own to name. */
static HRESULT WINAPI browser_hwnd(IWebBrowser2 *iface, SHANDLE_PTR *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	return E_FAIL;
}

static HRESULT WINAPI browser_full_name(IWebBrowser2 *iface, BSTR *out)
{
	if (out)
		*out = NULL;
	return E_FAIL;
}

static HRESULT WINAPI browser_path(IWebBrowser2 *iface, BSTR *out)
{
	if (out)
		*out = NULL;
	return E_FAIL;
}

#define FLAG(name, field) \
	static HRESULT WINAPI browser_get_##name(IWebBrowser2 *iface, VARIANT_BOOL *out) \
	{ \
		if (!out) \
			return E_POINTER; \
		*out = from_browser(iface)->field; \
		return S_OK; \
	} \
	static HRESULT WINAPI browser_put_##name(IWebBrowser2 *iface, VARIANT_BOOL value) \
	{ \
		from_browser(iface)->field = value ? VARIANT_TRUE : VARIANT_FALSE; \
		return S_OK; \
	}

FLAG(visible, visible)
FLAG(status_bar, status_bar)
FLAG(menu_bar, menu_bar)
FLAG(full_screen, full_screen)
FLAG(offline, offline)
FLAG(silent, silent)
FLAG(register_browser, register_browser)
FLAG(drop_target, drop_target)
FLAG(theater, theater)
FLAG(address_bar, address_bar)
FLAG(resizable, resizable)

static HRESULT WINAPI browser_status_text(IWebBrowser2 *iface, BSTR *out)
{
	const browser *control = from_browser(iface);
	if (!out)
		return E_POINTER;
	*out = SysAllocString(control->status_text ? control->status_text : L"");
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI browser_put_status_text(IWebBrowser2 *iface, BSTR text)
{
	set_status(from_browser(iface), text);
	return S_OK;
}

static HRESULT WINAPI browser_tool_bar(IWebBrowser2 *iface, int *out)
{
	if (!out)
		return E_POINTER;
	*out = from_browser(iface)->tool_bar;
	return S_OK;
}

static HRESULT WINAPI browser_put_tool_bar(IWebBrowser2 *iface, int value)
{
	from_browser(iface)->tool_bar = value;
	return S_OK;
}

/* Navigate2 takes the address as a variant, text or an item list; only text names a place here. */
static HRESULT WINAPI browser_navigate2(IWebBrowser2 *iface, VARIANT *url, VARIANT *flags, VARIANT *frame, VARIANT *data, VARIANT *headers)
{
	if (!url)
		return E_INVALIDARG;
	while (V_VT(url) == (VT_BYREF | VT_VARIANT))
		url = V_VARIANTREF(url);
	if (V_VT(url) == VT_BSTR)
		return navigate_with(from_browser(iface), V_BSTR(url), flags, frame, data, headers, TRUE);
	if (V_VT(url) == (VT_BYREF | VT_BSTR))
		return navigate_with(from_browser(iface), *V_BSTRREF(url), flags, frame, data, headers, TRUE);
	return E_INVALIDARG;
}

static HRESULT WINAPI browser_query_status(IWebBrowser2 *iface, OLECMDID command, OLECMDF *out)
{
	if (!out)
		return E_POINTER;
	OLECMD asked = {command, 0};
	const HRESULT status = IOleCommandTarget_QueryStatus(&from_browser(iface)->IOleCommandTarget_iface, NULL, 1, &asked, NULL);
	*out = asked.cmdf;
	return status;
}

static HRESULT WINAPI browser_exec(IWebBrowser2 *iface, OLECMDID command, OLECMDEXECOPT option, VARIANT *in, VARIANT *out)
{
	return IOleCommandTarget_Exec(&from_browser(iface)->IOleCommandTarget_iface, NULL, command, option, in, out);
}

static HRESULT WINAPI browser_show_bar(IWebBrowser2 *iface, VARIANT *bar, VARIANT *show, VARIANT *size)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI browser_ready_state(IWebBrowser2 *iface, READYSTATE *out)
{
	if (!out)
		return E_POINTER;
	const browser *control = from_browser(iface);
	if (control->pending)
		*out = control->announced ? READYSTATE_INTERACTIVE : READYSTATE_LOADING;
	else
		*out = control->location ? READYSTATE_COMPLETE : READYSTATE_UNINITIALIZED;
	return S_OK;
}

static const IWebBrowser2Vtbl browser_vtbl = {
	.QueryInterface = browser_query,
	.AddRef = browser_add_ref,
	.Release = browser_release,
	.GetTypeInfoCount = browser_type_info_count,
	.GetTypeInfo = browser_type_info,
	.GetIDsOfNames = browser_names,
	.Invoke = browser_invoke,
	.GoBack = browser_go_back,
	.GoForward = browser_go_forward,
	.GoHome = browser_go_home,
	.GoSearch = browser_go_search,
	.Navigate = browser_navigate,
	.Refresh = browser_refresh,
	.Refresh2 = browser_refresh2,
	.Stop = browser_stop,
	.get_Application = browser_application,
	.get_Parent = browser_parent,
	.get_Container = browser_container,
	.get_Document = browser_document,
	.get_TopLevelContainer = browser_top_level,
	.get_Type = browser_type,
	.get_Left = browser_left,
	.put_Left = browser_put_left,
	.get_Top = browser_top,
	.put_Top = browser_put_top,
	.get_Width = browser_width,
	.put_Width = browser_put_width,
	.get_Height = browser_height,
	.put_Height = browser_put_height,
	.get_LocationName = browser_location_name,
	.get_LocationURL = browser_location_url,
	.get_Busy = browser_busy,
	.Quit = browser_quit,
	.ClientToWindow = browser_client_to_window,
	.PutProperty = browser_put_property,
	.GetProperty = browser_get_property,
	.get_Name = browser_name,
	.get_HWND = browser_hwnd,
	.get_FullName = browser_full_name,
	.get_Path = browser_path,
	.get_Visible = browser_get_visible,
	.put_Visible = browser_put_visible,
	.get_StatusBar = browser_get_status_bar,
	.put_StatusBar = browser_put_status_bar,
	.get_StatusText = browser_status_text,
	.put_StatusText = browser_put_status_text,
	.get_ToolBar = browser_tool_bar,
	.put_ToolBar = browser_put_tool_bar,
	.get_MenuBar = browser_get_menu_bar,
	.put_MenuBar = browser_put_menu_bar,
	.get_FullScreen = browser_get_full_screen,
	.put_FullScreen = browser_put_full_screen,
	.Navigate2 = browser_navigate2,
	.QueryStatusWB = browser_query_status,
	.ExecWB = browser_exec,
	.ShowBrowserBar = browser_show_bar,
	.get_ReadyState = browser_ready_state,
	.get_Offline = browser_get_offline,
	.put_Offline = browser_put_offline,
	.get_Silent = browser_get_silent,
	.put_Silent = browser_put_silent,
	.get_RegisterAsBrowser = browser_get_register_browser,
	.put_RegisterAsBrowser = browser_put_register_browser,
	.get_RegisterAsDropTarget = browser_get_drop_target,
	.put_RegisterAsDropTarget = browser_put_drop_target,
	.get_TheaterMode = browser_get_theater,
	.put_TheaterMode = browser_put_theater,
	.get_AddressBar = browser_get_address_bar,
	.put_AddressBar = browser_put_address_bar,
	.get_Resizable = browser_get_resizable,
	.put_Resizable = browser_put_resizable,
};

static HRESULT WINAPI object_query(IOleObject *iface, REFIID iid, void **out)
{
	return browser_query(&from_object(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI object_add_ref(IOleObject *iface)
{
	return browser_add_ref(&from_object(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI object_release(IOleObject *iface)
{
	return browser_release(&from_object(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI object_set_site(IOleObject *iface, IOleClientSite *site)
{
	browser *control = from_object(iface);
	if (site)
		IOleClientSite_AddRef(site);
	if (control->site)
		IOleClientSite_Release(control->site);
	control->site = site;
	return S_OK;
}

static HRESULT WINAPI object_get_site(IOleObject *iface, IOleClientSite **out)
{
	browser *control = from_object(iface);
	if (!out)
		return E_POINTER;
	*out = control->site;
	if (control->site)
		IOleClientSite_AddRef(control->site);
	return S_OK;
}

static HRESULT WINAPI object_host_names(IOleObject *iface, LPCOLESTR application, LPCOLESTR object)
{
	return S_OK;
}

static HRESULT WINAPI object_close(IOleObject *iface, DWORD option)
{
	deactivate(from_object(iface));
	return S_OK;
}

static HRESULT WINAPI object_set_moniker(IOleObject *iface, DWORD which, IMoniker *moniker)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI object_get_moniker(IOleObject *iface, DWORD assign, DWORD which, IMoniker **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI object_init_from_data(IOleObject *iface, IDataObject *data, BOOL creation, DWORD reserved)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI object_clipboard_data(IOleObject *iface, DWORD reserved, IDataObject **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI object_do_verb(IOleObject *iface, LONG verb, LPMSG message, IOleClientSite *site, LONG index, HWND parent, LPCRECT position)
{
	browser *control = from_object(iface);
	switch (verb) {
	case OLEIVERB_PRIMARY:
	case OLEIVERB_SHOW:
	case OLEIVERB_UIACTIVATE:
		return activate(control, site, TRUE, parent);
	case OLEIVERB_INPLACEACTIVATE:
		return activate(control, site, FALSE, parent);
	case OLEIVERB_HIDE:
		if (control->window)
			ShowWindow(control->window, SW_HIDE);
		return S_OK;
	case OLEIVERB_DISCARDUNDOSTATE:
		return S_OK;
	default:
		return OLEOBJ_S_INVALIDVERB;
	}
}

static HRESULT WINAPI object_enum_verbs(IOleObject *iface, IEnumOLEVERB **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI object_update(IOleObject *iface)
{
	return S_OK;
}

static HRESULT WINAPI object_up_to_date(IOleObject *iface)
{
	return S_OK;
}

static HRESULT WINAPI object_user_class(IOleObject *iface, CLSID *out)
{
	if (!out)
		return E_POINTER;
	*out = browser_class;
	return S_OK;
}

static HRESULT WINAPI object_user_type(IOleObject *iface, DWORD form, LPOLESTR *out)
{
	return OLE_S_USEREG;
}

static HRESULT WINAPI object_set_extent(IOleObject *iface, DWORD aspect, SIZEL *size)
{
	if (!size)
		return E_INVALIDARG;
	from_object(iface)->extent = *size;
	return S_OK;
}

static HRESULT WINAPI object_get_extent(IOleObject *iface, DWORD aspect, SIZEL *size)
{
	if (!size)
		return E_INVALIDARG;
	*size = from_object(iface)->extent;
	return S_OK;
}

/* The control's look never changes from a page, so there is nothing to tell an advise sink. */
static HRESULT WINAPI object_advise(IOleObject *iface, IAdviseSink *sink, DWORD *cookie)
{
	if (!cookie)
		return E_POINTER;
	*cookie = 1;
	return S_OK;
}

static HRESULT WINAPI object_unadvise(IOleObject *iface, DWORD cookie)
{
	return S_OK;
}

static HRESULT WINAPI object_enum_advise(IOleObject *iface, IEnumSTATDATA **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI object_misc_status(IOleObject *iface, DWORD aspect, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = OLEMISC_SETCLIENTSITEFIRST | OLEMISC_ACTIVATEWHENVISIBLE | OLEMISC_INSIDEOUT | OLEMISC_CANTLINKINSIDE | OLEMISC_RECOMPOSEONRESIZE;
	return S_OK;
}

static HRESULT WINAPI object_color_scheme(IOleObject *iface, LOGPALETTE *palette)
{
	return E_NOTIMPL;
}

static const IOleObjectVtbl object_vtbl = {
	.QueryInterface = object_query,
	.AddRef = object_add_ref,
	.Release = object_release,
	.SetClientSite = object_set_site,
	.GetClientSite = object_get_site,
	.SetHostNames = object_host_names,
	.Close = object_close,
	.SetMoniker = object_set_moniker,
	.GetMoniker = object_get_moniker,
	.InitFromData = object_init_from_data,
	.GetClipboardData = object_clipboard_data,
	.DoVerb = object_do_verb,
	.EnumVerbs = object_enum_verbs,
	.Update = object_update,
	.IsUpToDate = object_up_to_date,
	.GetUserClassID = object_user_class,
	.GetUserType = object_user_type,
	.SetExtent = object_set_extent,
	.GetExtent = object_get_extent,
	.Advise = object_advise,
	.Unadvise = object_unadvise,
	.EnumAdvise = object_enum_advise,
	.GetMiscStatus = object_misc_status,
	.SetColorScheme = object_color_scheme,
};

static HRESULT WINAPI in_place_query(IOleInPlaceObject *iface, REFIID iid, void **out)
{
	return browser_query(&from_in_place(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI in_place_add_ref(IOleInPlaceObject *iface)
{
	return browser_add_ref(&from_in_place(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI in_place_release(IOleInPlaceObject *iface)
{
	return browser_release(&from_in_place(iface)->IWebBrowser2_iface);
}

static HRESULT control_window(const browser *control, HWND *out)
{
	if (!out)
		return E_POINTER;
	*out = control->window;
	return control->window ? S_OK : E_FAIL;
}

static HRESULT WINAPI in_place_window(IOleInPlaceObject *iface, HWND *out)
{
	return control_window(from_in_place(iface), out);
}

static HRESULT WINAPI in_place_help(IOleInPlaceObject *iface, BOOL enter)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI in_place_deactivate(IOleInPlaceObject *iface)
{
	deactivate(from_in_place(iface));
	return S_OK;
}

static HRESULT WINAPI in_place_ui_deactivate(IOleInPlaceObject *iface)
{
	leave_keys(from_in_place(iface));
	return S_OK;
}

static HRESULT WINAPI in_place_rects(IOleInPlaceObject *iface, LPCRECT position, LPCRECT clip)
{
	browser *control = from_in_place(iface);
	if (!position)
		return E_INVALIDARG;
	control->position = *position;
	place_window(control);
	return S_OK;
}

static HRESULT WINAPI in_place_reactivate(IOleInPlaceObject *iface)
{
	return E_NOTIMPL;
}

static const IOleInPlaceObjectVtbl in_place_vtbl = {
	.QueryInterface = in_place_query,
	.AddRef = in_place_add_ref,
	.Release = in_place_release,
	.GetWindow = in_place_window,
	.ContextSensitiveHelp = in_place_help,
	.InPlaceDeactivate = in_place_deactivate,
	.UIDeactivate = in_place_ui_deactivate,
	.SetObjectRects = in_place_rects,
	.ReactivateAndUndo = in_place_reactivate,
};

static HRESULT WINAPI active_query(IOleInPlaceActiveObject *iface, REFIID iid, void **out)
{
	return browser_query(&from_active(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI active_add_ref(IOleInPlaceActiveObject *iface)
{
	return browser_add_ref(&from_active(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI active_release(IOleInPlaceActiveObject *iface)
{
	return browser_release(&from_active(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI active_window(IOleInPlaceActiveObject *iface, HWND *out)
{
	return control_window(from_active(iface), out);
}

static HRESULT WINAPI active_help(IOleInPlaceActiveObject *iface, BOOL enter)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI active_accelerator(IOleInPlaceActiveObject *iface, LPMSG message)
{
	IOleInPlaceActiveObject *page;
	if (FAILED(page_query(from_active(iface), &in_place_active_iid, (void **)&page)))
		return S_FALSE;
	const HRESULT status = IOleInPlaceActiveObject_TranslateAccelerator(page, message);
	IOleInPlaceActiveObject_Release(page);
	return status;
}

static HRESULT WINAPI active_frame_activate(IOleInPlaceActiveObject *iface, BOOL activate)
{
	return S_OK;
}

static HRESULT WINAPI active_document_activate(IOleInPlaceActiveObject *iface, BOOL activate)
{
	return S_OK;
}

static HRESULT WINAPI active_resize_border(IOleInPlaceActiveObject *iface, LPCRECT border, IOleInPlaceUIWindow *window, BOOL frame)
{
	return S_OK;
}

static HRESULT WINAPI active_modeless(IOleInPlaceActiveObject *iface, BOOL enable)
{
	return S_OK;
}

static const IOleInPlaceActiveObjectVtbl active_vtbl = {
	.QueryInterface = active_query,
	.AddRef = active_add_ref,
	.Release = active_release,
	.GetWindow = active_window,
	.ContextSensitiveHelp = active_help,
	.TranslateAccelerator = active_accelerator,
	.OnFrameWindowActivate = active_frame_activate,
	.OnDocWindowActivate = active_document_activate,
	.ResizeBorder = active_resize_border,
	.EnableModeless = active_modeless,
};

static HRESULT WINAPI control_query(IOleControl *iface, REFIID iid, void **out)
{
	return browser_query(&from_control(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI control_add_ref(IOleControl *iface)
{
	return browser_add_ref(&from_control(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI control_release(IOleControl *iface)
{
	return browser_release(&from_control(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI control_info(IOleControl *iface, CONTROLINFO *info)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI control_mnemonic(IOleControl *iface, MSG *message)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI control_ambient(IOleControl *iface, DISPID property)
{
	return S_OK;
}

static HRESULT WINAPI control_freeze(IOleControl *iface, BOOL freeze)
{
	return S_OK;
}

static const IOleControlVtbl control_vtbl = {
	.QueryInterface = control_query,
	.AddRef = control_add_ref,
	.Release = control_release,
	.GetControlInfo = control_info,
	.OnMnemonic = control_mnemonic,
	.OnAmbientPropertyChange = control_ambient,
	.FreezeEvents = control_freeze,
};

static HRESULT WINAPI container_query(IConnectionPointContainer *iface, REFIID iid, void **out)
{
	return browser_query(&from_container(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI container_add_ref(IConnectionPointContainer *iface)
{
	return browser_add_ref(&from_container(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI container_release(IConnectionPointContainer *iface)
{
	return browser_release(&from_container(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI container_enum(IConnectionPointContainer *iface, IEnumConnectionPoints **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static const IID *const point_iids[POINT_COUNT] = {&events2_iid, &DIID_DWebBrowserEvents, &IID_IPropertyNotifySink};

static HRESULT WINAPI container_find(IConnectionPointContainer *iface, REFIID iid, IConnectionPoint **out)
{
	browser *control = from_container(iface);
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (int which = 0; which < POINT_COUNT; which++)
		if (IsEqualIID(iid, point_iids[which])) {
			*out = &control->points[which].IConnectionPoint_iface;
			IWebBrowser2_AddRef(&control->IWebBrowser2_iface);
			return S_OK;
		}
	trace_guid("control sends no", iid);
	return CONNECT_E_NOCONNECTION;
}

static const IConnectionPointContainerVtbl container_vtbl = {
	.QueryInterface = container_query,
	.AddRef = container_add_ref,
	.Release = container_release,
	.EnumConnectionPoints = container_enum,
	.FindConnectionPoint = container_find,
};

static HRESULT WINAPI point_query(IConnectionPoint *iface, REFIID iid, void **out)
{
	browser *control = from_point(iface)->control;
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &unknown_iid) || IsEqualIID(iid, &point_iid)) {
		*out = iface;
		IWebBrowser2_AddRef(&control->IWebBrowser2_iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI point_add_ref(IConnectionPoint *iface)
{
	return browser_add_ref(&from_point(iface)->control->IWebBrowser2_iface);
}

static ULONG WINAPI point_release(IConnectionPoint *iface)
{
	return browser_release(&from_point(iface)->control->IWebBrowser2_iface);
}

static HRESULT WINAPI point_interface(IConnectionPoint *iface, IID *out)
{
	if (!out)
		return E_POINTER;
	const event_point *point = from_point(iface);
	*out = *point_iids[point - point->control->points];
	return S_OK;
}

static HRESULT WINAPI point_container(IConnectionPoint *iface, IConnectionPointContainer **out)
{
	browser *control = from_point(iface)->control;
	if (!out)
		return E_POINTER;
	*out = &control->IConnectionPointContainer_iface;
	IWebBrowser2_AddRef(&control->IWebBrowser2_iface);
	return S_OK;
}

static HRESULT WINAPI point_advise(IConnectionPoint *iface, IUnknown *sink, DWORD *cookie)
{
	event_point *point = from_point(iface);
	const int which = (int)(point - point->control->points);
	IUnknown *own = NULL;
	if (!sink || !cookie)
		return E_POINTER;
	*cookie = 0;
	if (FAILED(IUnknown_QueryInterface(sink, point_iids[which], (void **)&own)) &&
		(which == POINT_PROPERTIES || FAILED(IUnknown_QueryInterface(sink, &dispatch_iid, (void **)&own))))
		return CONNECT_E_CANNOTCONNECT;
	for (int i = 0; i < SINKS; i++) {
		if (point->sinks[i])
			continue;
		point->sinks[i] = own;
		*cookie = i + 1;
		return S_OK;
	}
	IUnknown_Release(own);
	return CONNECT_E_ADVISELIMIT;
}

static HRESULT WINAPI point_unadvise(IConnectionPoint *iface, DWORD cookie)
{
	event_point *point = from_point(iface);
	if (!cookie || cookie > SINKS || !point->sinks[cookie - 1])
		return CONNECT_E_NOCONNECTION;
	IUnknown *sink = point->sinks[cookie - 1];
	point->sinks[cookie - 1] = NULL;
	IUnknown_Release(sink);
	return S_OK;
}

static HRESULT WINAPI point_enum(IConnectionPoint *iface, IEnumConnections **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static const IConnectionPointVtbl point_vtbl = {
	.QueryInterface = point_query,
	.AddRef = point_add_ref,
	.Release = point_release,
	.GetConnectionInterface = point_interface,
	.GetConnectionPointContainer = point_container,
	.Advise = point_advise,
	.Unadvise = point_unadvise,
	.EnumConnections = point_enum,
};

static HRESULT WINAPI persist_query(IPersistStreamInit *iface, REFIID iid, void **out)
{
	return browser_query(&from_persist(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI persist_add_ref(IPersistStreamInit *iface)
{
	return browser_add_ref(&from_persist(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI persist_release(IPersistStreamInit *iface)
{
	return browser_release(&from_persist(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI persist_class(IPersistStreamInit *iface, CLSID *out)
{
	if (!out)
		return E_POINTER;
	*out = browser_class;
	return S_OK;
}

static HRESULT WINAPI persist_dirty(IPersistStreamInit *iface)
{
	return S_FALSE;
}

/* The control keeps no state worth saving, so loading and saving have nothing to carry. */
static HRESULT WINAPI persist_load(IPersistStreamInit *iface, LPSTREAM stream)
{
	return S_OK;
}

static HRESULT WINAPI persist_save(IPersistStreamInit *iface, LPSTREAM stream, BOOL clear)
{
	return S_OK;
}

static HRESULT WINAPI persist_size(IPersistStreamInit *iface, ULARGE_INTEGER *size)
{
	if (!size)
		return E_POINTER;
	size->QuadPart = 0;
	return S_OK;
}

static HRESULT WINAPI persist_init(IPersistStreamInit *iface)
{
	return S_OK;
}

static const IPersistStreamInitVtbl persist_vtbl = {
	.QueryInterface = persist_query,
	.AddRef = persist_add_ref,
	.Release = persist_release,
	.GetClassID = persist_class,
	.IsDirty = persist_dirty,
	.Load = persist_load,
	.Save = persist_save,
	.GetSizeMax = persist_size,
	.InitNew = persist_init,
};

static HRESULT WINAPI bag_query(IPersistPropertyBag *iface, REFIID iid, void **out)
{
	return browser_query(&from_bag(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI bag_add_ref(IPersistPropertyBag *iface)
{
	return browser_add_ref(&from_bag(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI bag_release(IPersistPropertyBag *iface)
{
	return browser_release(&from_bag(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI bag_class(IPersistPropertyBag *iface, CLSID *out)
{
	return persist_class(&from_bag(iface)->IPersistStreamInit_iface, out);
}

static HRESULT WINAPI bag_init(IPersistPropertyBag *iface)
{
	return S_OK;
}

static HRESULT WINAPI bag_load(IPersistPropertyBag *iface, IPropertyBag *bag, IErrorLog *log)
{
	VARIANT value;
	V_VT(&value) = VT_BSTR;
	V_BSTR(&value) = NULL;
	if (SUCCEEDED(IPropertyBag_Read(bag, L"Location", &value, log)) && V_VT(&value) == VT_BSTR && V_BSTR(&value) && *V_BSTR(&value))
		navigate(from_bag(iface), V_BSTR(&value));
	VariantClear(&value);
	return S_OK;
}

static HRESULT WINAPI bag_save(IPersistPropertyBag *iface, IPropertyBag *bag, BOOL clear, BOOL all)
{
	return S_OK;
}

static const IPersistPropertyBagVtbl bag_vtbl = {
	.QueryInterface = bag_query,
	.AddRef = bag_add_ref,
	.Release = bag_release,
	.GetClassID = bag_class,
	.InitNew = bag_init,
	.Load = bag_load,
	.Save = bag_save,
};

static HRESULT WINAPI target_query(IOleCommandTarget *iface, REFIID iid, void **out)
{
	return browser_query(&from_target(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI target_add_ref(IOleCommandTarget *iface)
{
	return browser_add_ref(&from_target(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI target_release(IOleCommandTarget *iface)
{
	return browser_release(&from_target(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI target_status(IOleCommandTarget *iface, const GUID *group, ULONG count, OLECMD *commands, OLECMDTEXT *text)
{
	IOleCommandTarget *page;
	if (SUCCEEDED(page_query(from_target(iface), &IID_IOleCommandTarget, (void **)&page))) {
		const HRESULT status = IOleCommandTarget_QueryStatus(page, group, count, commands, text);
		IOleCommandTarget_Release(page);
		return status;
	}
	if (group)
		return OLECMDERR_E_UNKNOWNGROUP;
	for (ULONG i = 0; i < count; i++)
		commands[i].cmdf = commands[i].cmdID == OLECMDID_REFRESH || commands[i].cmdID == OLECMDID_STOP ? OLECMDF_SUPPORTED | OLECMDF_ENABLED : 0;
	return S_OK;
}

static HRESULT WINAPI target_exec(IOleCommandTarget *iface, const GUID *group, DWORD command, DWORD option, VARIANT *in, VARIANT *out)
{
	browser *control = from_target(iface);
	IOleCommandTarget *page;
	if (SUCCEEDED(page_query(control, &IID_IOleCommandTarget, (void **)&page))) {
		const HRESULT status = IOleCommandTarget_Exec(page, group, command, option, in, out);
		IOleCommandTarget_Release(page);
		return status;
	}
	if (group)
		return OLECMDERR_E_UNKNOWNGROUP;
	if (command == OLECMDID_REFRESH)
		return browser_refresh(&control->IWebBrowser2_iface);
	return command == OLECMDID_STOP ? browser_stop(&control->IWebBrowser2_iface) : OLECMDERR_E_NOTSUPPORTED;
}

static const IOleCommandTargetVtbl target_vtbl = {
	.QueryInterface = target_query,
	.AddRef = target_add_ref,
	.Release = target_release,
	.QueryStatus = target_status,
	.Exec = target_exec,
};

static HRESULT WINAPI services_query(IServiceProvider *iface, REFIID iid, void **out)
{
	return browser_query(&from_services(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI services_add_ref(IServiceProvider *iface)
{
	return browser_add_ref(&from_services(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI services_release(IServiceProvider *iface)
{
	return browser_release(&from_services(iface)->IWebBrowser2_iface);
}

/* The browser itself is a service of its pages; any other comes from the host. */
static HRESULT WINAPI services_service(IServiceProvider *iface, REFGUID service, REFIID iid, void **out)
{
	browser *control = from_services(iface);
	IServiceProvider *host;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualGUID(service, &web_browser_app_iid) || IsEqualGUID(service, &web_browser2_iid))
		return browser_query(&control->IWebBrowser2_iface, iid, out);
	if (FAILED(host_interface(control, &IID_IServiceProvider, (void **)&host)))
		return E_NOINTERFACE;
	const HRESULT status = IServiceProvider_QueryService(host, service, iid, out);
	IServiceProvider_Release(host);
	return status;
}

static const IServiceProviderVtbl services_vtbl = {
	.QueryInterface = services_query,
	.AddRef = services_add_ref,
	.Release = services_release,
	.QueryService = services_service,
};

static HRESULT WINAPI class_info_query(IProvideClassInfo2 *iface, REFIID iid, void **out)
{
	return browser_query(&from_class_info(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI class_info_add_ref(IProvideClassInfo2 *iface)
{
	return browser_add_ref(&from_class_info(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI class_info_release(IProvideClassInfo2 *iface)
{
	return browser_release(&from_class_info(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI class_info_info(IProvideClassInfo2 *iface, ITypeInfo **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI class_info_guid(IProvideClassInfo2 *iface, DWORD kind, GUID *out)
{
	if (!out)
		return E_POINTER;
	if (kind != GUIDKIND_DEFAULT_SOURCE_DISP_IID)
		return E_INVALIDARG;
	*out = events2_iid;
	return S_OK;
}

static const IProvideClassInfo2Vtbl class_info_vtbl = {
	.QueryInterface = class_info_query,
	.AddRef = class_info_add_ref,
	.Release = class_info_release,
	.GetClassInfo = class_info_info,
	.GetGUID = class_info_guid,
};

static HRESULT WINAPI view_query(IViewObject2 *iface, REFIID iid, void **out)
{
	return browser_query(&from_view(iface)->IWebBrowser2_iface, iid, out);
}

static ULONG WINAPI view_add_ref(IViewObject2 *iface)
{
	return browser_add_ref(&from_view(iface)->IWebBrowser2_iface);
}

static ULONG WINAPI view_release(IViewObject2 *iface)
{
	return browser_release(&from_view(iface)->IWebBrowser2_iface);
}

static HRESULT WINAPI view_draw(IViewObject2 *iface, DWORD aspect, LONG index, void *hint, DVTARGETDEVICE *target, HDC reference, HDC dc, LPCRECTL bounds,
	LPCRECTL window, BOOL(CALLBACK *go_on)(ULONG_PTR), ULONG_PTR value)
{
	IViewObject *page;
	if (FAILED(page_query(from_view(iface), &IID_IViewObject, (void **)&page)))
		return OLE_E_BLANK;
	const HRESULT status = IViewObject_Draw(page, aspect, index, hint, target, reference, dc, bounds, window, go_on, value);
	IViewObject_Release(page);
	return status;
}

static HRESULT WINAPI view_colors(IViewObject2 *iface, DWORD aspect, LONG index, void *hint, DVTARGETDEVICE *target, HDC reference, LOGPALETTE **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI view_freeze(IViewObject2 *iface, DWORD aspect, LONG index, void *hint, DWORD *cookie)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI view_unfreeze(IViewObject2 *iface, DWORD cookie)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI view_set_advise(IViewObject2 *iface, DWORD aspects, DWORD flags, IAdviseSink *sink)
{
	return S_OK;
}

static HRESULT WINAPI view_get_advise(IViewObject2 *iface, DWORD *aspects, DWORD *flags, IAdviseSink **sink)
{
	if (sink)
		*sink = NULL;
	return S_OK;
}

static HRESULT WINAPI view_extent(IViewObject2 *iface, DWORD aspect, LONG index, DVTARGETDEVICE *target, SIZEL *size)
{
	return object_get_extent(&from_view(iface)->IOleObject_iface, aspect, size);
}

static const IViewObject2Vtbl view_vtbl = {
	.QueryInterface = view_query,
	.AddRef = view_add_ref,
	.Release = view_release,
	.Draw = view_draw,
	.GetColorSet = view_colors,
	.Freeze = view_freeze,
	.Unfreeze = view_unfreeze,
	.SetAdvise = view_set_advise,
	.GetAdvise = view_get_advise,
	.GetExtent = view_extent,
};

static HRESULT create_browser(REFIID iid, void **out)
{
	browser *control = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*control));
	if (!control)
		return E_OUTOFMEMORY;
	control->IWebBrowser2_iface.lpVtbl = &browser_vtbl;
	control->IOleObject_iface.lpVtbl = &object_vtbl;
	control->IOleInPlaceObject_iface.lpVtbl = &in_place_vtbl;
	control->IOleInPlaceActiveObject_iface.lpVtbl = &active_vtbl;
	control->IOleControl_iface.lpVtbl = &control_vtbl;
	control->IConnectionPointContainer_iface.lpVtbl = &container_vtbl;
	for (int which = 0; which < POINT_COUNT; which++) {
		control->points[which].IConnectionPoint_iface.lpVtbl = &point_vtbl;
		control->points[which].control = control;
	}
	control->IPersistStreamInit_iface.lpVtbl = &persist_vtbl;
	control->IPersistPropertyBag_iface.lpVtbl = &bag_vtbl;
	control->IOleCommandTarget_iface.lpVtbl = &target_vtbl;
	control->IServiceProvider_iface.lpVtbl = &services_vtbl;
	control->IProvideClassInfo2_iface.lpVtbl = &class_info_vtbl;
	control->IViewObject2_iface.lpVtbl = &view_vtbl;
	control->refs = 1;
	control->visible = VARIANT_TRUE;
	control->register_browser = VARIANT_FALSE;
	control->drop_target = VARIANT_TRUE;
	control->resizable = VARIANT_TRUE;
	InterlockedIncrement(&locks);
	const HRESULT status = browser_query(&control->IWebBrowser2_iface, iid, out);
	browser_release(&control->IWebBrowser2_iface);
	return status;
}

static IClassFactory browser_factory, shortcut_factory;

static HRESULT WINAPI factory_query(IClassFactory *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &unknown_iid) || IsEqualIID(iid, &factory_iid)) {
		*out = iface;
		return S_OK;
	}
	trace_guid("class factory has no", iid);
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI factory_add_ref(IClassFactory *iface)
{
	return 2;
}

static ULONG WINAPI factory_release(IClassFactory *iface)
{
	return 1;
}

static HRESULT WINAPI factory_create(IClassFactory *iface, IUnknown *outer, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	return iface == &shortcut_factory ? create_shortcut(iid, out) : create_browser(iid, out);
}

static HRESULT WINAPI factory_lock(IClassFactory *iface, BOOL lock)
{
	if (lock)
		InterlockedIncrement(&locks);
	else
		InterlockedDecrement(&locks);
	return S_OK;
}

static const IClassFactoryVtbl factory_vtbl = {factory_query, factory_add_ref, factory_release, factory_create, factory_lock};
static IClassFactory browser_factory = {&factory_vtbl}, shortcut_factory = {&factory_vtbl};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualCLSID(clsid, &browser_class))
		return factory_query(&browser_factory, iid, out);
	return IsEqualCLSID(clsid, &CLSID_InternetShortcut) ? factory_query(&shortcut_factory, iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
	return locks ? S_FALSE : S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		module = instance;
		DisableThreadLibraryCalls(instance);
	}
	return TRUE;
}
