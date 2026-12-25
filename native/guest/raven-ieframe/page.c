/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The page of the WebBrowser control: the document of the HTML component in the control's window. The control is its container: it gives the
 * page the place, answers for the browser, passes what the control's host offers and hears how the page is coming along. */
#include "browser.h"

struct page {
	IOleClientSite IOleClientSite_iface;
	IOleInPlaceSite IOleInPlaceSite_iface;
	IOleInPlaceFrame IOleInPlaceFrame_iface;
	IOleCommandTarget IOleCommandTarget_iface;
	IServiceProvider IServiceProvider_iface;
	IPropertyNotifySink IPropertyNotifySink_iface;
	IDispatch IDispatch_iface;
	LONG refs;
	/* NULL when the control has gone on to another page. */
	browser *control;
	IUnknown *document;
	IConnectionPoint *point;
	DWORD cookie;
	BOOL opening;
};

static HRESULT query(page *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IOleClientSite))
		*out = &self->IOleClientSite_iface;
	else if (IsEqualIID(iid, &IID_IOleInPlaceSite) || IsEqualIID(iid, &IID_IOleWindow))
		*out = &self->IOleInPlaceSite_iface;
	else if (IsEqualIID(iid, &IID_IOleInPlaceFrame) || IsEqualIID(iid, &IID_IOleInPlaceUIWindow))
		*out = &self->IOleInPlaceFrame_iface;
	else if (IsEqualIID(iid, &IID_IOleCommandTarget))
		*out = &self->IOleCommandTarget_iface;
	else if (IsEqualIID(iid, &IID_IServiceProvider))
		*out = &self->IServiceProvider_iface;
	else if (IsEqualIID(iid, &IID_IPropertyNotifySink))
		*out = &self->IPropertyNotifySink_iface;
	else if (IsEqualIID(iid, &IID_IDispatch))
		*out = &self->IDispatch_iface;
	/* How the page looks and what it may do is between the page and the control's host. */
	else if (self->control && (IsEqualIID(iid, &IID_IDocHostUIHandler) || IsEqualIID(iid, &IID_IDocHostShowUI)))
		return host_interface(self->control, iid, out);
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG release(page *self)
{
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs)
		HeapFree(GetProcessHeap(), 0, self);
	return refs;
}

#define FACE(type, prefix) \
	static page *from_##prefix(type *iface) \
	{ \
		return CONTAINING_RECORD(iface, page, type##_iface); \
	} \
	static HRESULT WINAPI prefix##_query(type *iface, REFIID iid, void **out) \
	{ \
		return query(from_##prefix(iface), iid, out); \
	} \
	static ULONG WINAPI prefix##_add_ref(type *iface) \
	{ \
		return InterlockedIncrement(&from_##prefix(iface)->refs); \
	} \
	static ULONG WINAPI prefix##_release(type *iface) \
	{ \
		return release(from_##prefix(iface)); \
	}

FACE(IOleClientSite, site)
FACE(IOleInPlaceSite, place)
FACE(IOleInPlaceFrame, frame)
FACE(IOleCommandTarget, target)
FACE(IServiceProvider, services)
FACE(IPropertyNotifySink, notify)
FACE(IDispatch, ambient)

static HRESULT WINAPI site_save(IOleClientSite *iface)
{
	return S_OK;
}

static HRESULT WINAPI site_moniker(IOleClientSite *iface, DWORD assign, DWORD which, IMoniker **out)
{
	*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI site_container(IOleClientSite *iface, IOleContainer **out)
{
	const page *self = from_site(iface);
	*out = NULL;
	return self->control && self->control->site ? IOleClientSite_GetContainer(self->control->site, out) : E_NOINTERFACE;
}

static HRESULT WINAPI site_show(IOleClientSite *iface)
{
	return S_OK;
}

static HRESULT WINAPI site_shown(IOleClientSite *iface, BOOL show)
{
	return S_OK;
}

static HRESULT WINAPI site_layout(IOleClientSite *iface)
{
	return E_NOTIMPL;
}

static const IOleClientSiteVtbl site_vtbl = {
	.QueryInterface = site_query,
	.AddRef = site_add_ref,
	.Release = site_release,
	.SaveObject = site_save,
	.GetMoniker = site_moniker,
	.GetContainer = site_container,
	.ShowObject = site_show,
	.OnShowWindow = site_shown,
	.RequestNewObjectLayout = site_layout,
};

static HRESULT control_window(const page *self, HWND *out)
{
	*out = self->control ? self->control->window : NULL;
	return *out ? S_OK : E_FAIL;
}

static HRESULT WINAPI place_window(IOleInPlaceSite *iface, HWND *out)
{
	return control_window(from_place(iface), out);
}

static HRESULT WINAPI place_help(IOleInPlaceSite *iface, BOOL enter)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI place_can_activate(IOleInPlaceSite *iface)
{
	HWND window;
	return SUCCEEDED(control_window(from_place(iface), &window)) ? S_OK : S_FALSE;
}

static HRESULT WINAPI place_on_activate(IOleInPlaceSite *iface)
{
	return S_OK;
}

static HRESULT WINAPI place_on_keys(IOleInPlaceSite *iface)
{
	const page *self = from_place(iface);
	return self->control ? take_keys(self->control) : S_OK;
}

static HRESULT WINAPI place_context(IOleInPlaceSite *iface, IOleInPlaceFrame **frame, IOleInPlaceUIWindow **document, LPRECT position, LPRECT clip,
	LPOLEINPLACEFRAMEINFO info)
{
	page *self = from_place(iface);
	HWND window;
	*frame = NULL;
	*document = NULL;
	if (FAILED(control_window(self, &window)))
		return E_FAIL;
	GetClientRect(window, position);
	*clip = *position;
	*frame = &self->IOleInPlaceFrame_iface;
	InterlockedIncrement(&self->refs);
	info->fMDIApp = FALSE;
	info->hwndFrame = GetAncestor(window, GA_ROOT);
	info->haccel = NULL;
	info->cAccelEntries = 0;
	return S_OK;
}

static HRESULT WINAPI place_scroll(IOleInPlaceSite *iface, SIZE by)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI place_on_keys_left(IOleInPlaceSite *iface, BOOL undoable)
{
	const page *self = from_place(iface);
	if (self->control)
		leave_keys(self->control);
	return S_OK;
}

static HRESULT WINAPI place_on_deactivate(IOleInPlaceSite *iface)
{
	return S_OK;
}

static HRESULT WINAPI place_discard_undo(IOleInPlaceSite *iface)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI place_undo(IOleInPlaceSite *iface)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI place_moved(IOleInPlaceSite *iface, LPCRECT position)
{
	return S_OK;
}

static const IOleInPlaceSiteVtbl place_vtbl = {
	.QueryInterface = place_query,
	.AddRef = place_add_ref,
	.Release = place_release,
	.GetWindow = place_window,
	.ContextSensitiveHelp = place_help,
	.CanInPlaceActivate = place_can_activate,
	.OnInPlaceActivate = place_on_activate,
	.OnUIActivate = place_on_keys,
	.GetWindowContext = place_context,
	.Scroll = place_scroll,
	.OnUIDeactivate = place_on_keys_left,
	.OnInPlaceDeactivate = place_on_deactivate,
	.DiscardUndoState = place_discard_undo,
	.DeactivateAndUndo = place_undo,
	.OnPosRectChange = place_moved,
};

static HRESULT WINAPI frame_window(IOleInPlaceFrame *iface, HWND *out)
{
	const HRESULT status = control_window(from_frame(iface), out);
	if (SUCCEEDED(status))
		*out = GetAncestor(*out, GA_ROOT);
	return status;
}

static HRESULT WINAPI frame_help(IOleInPlaceFrame *iface, BOOL enter)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI frame_border(IOleInPlaceFrame *iface, LPRECT border)
{
	return INPLACE_E_NOTOOLSPACE;
}

static HRESULT WINAPI frame_request_border(IOleInPlaceFrame *iface, LPCBORDERWIDTHS widths)
{
	return INPLACE_E_NOTOOLSPACE;
}

static HRESULT WINAPI frame_set_border(IOleInPlaceFrame *iface, LPCBORDERWIDTHS widths)
{
	return S_OK;
}

/* The host's frame knows the control, which asks the page. */
static HRESULT WINAPI frame_active(IOleInPlaceFrame *iface, IOleInPlaceActiveObject *active, LPCOLESTR name)
{
	return S_OK;
}

static HRESULT WINAPI frame_insert_menus(IOleInPlaceFrame *iface, HMENU menu, LPOLEMENUGROUPWIDTHS widths)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI frame_menu(IOleInPlaceFrame *iface, HMENU menu, HOLEMENU handle, HWND window)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI frame_remove_menus(IOleInPlaceFrame *iface, HMENU menu)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI frame_status(IOleInPlaceFrame *iface, LPCOLESTR text)
{
	const page *self = from_frame(iface);
	if (self->control)
		set_status(self->control, text);
	return S_OK;
}

static HRESULT WINAPI frame_modeless(IOleInPlaceFrame *iface, BOOL enable)
{
	return S_OK;
}

static HRESULT WINAPI frame_key(IOleInPlaceFrame *iface, LPMSG message, WORD id)
{
	return S_FALSE;
}

static const IOleInPlaceFrameVtbl frame_vtbl = {
	.QueryInterface = frame_query,
	.AddRef = frame_add_ref,
	.Release = frame_release,
	.GetWindow = frame_window,
	.ContextSensitiveHelp = frame_help,
	.GetBorder = frame_border,
	.RequestBorderSpace = frame_request_border,
	.SetBorderSpace = frame_set_border,
	.SetActiveObject = frame_active,
	.InsertMenus = frame_insert_menus,
	.SetMenu = frame_menu,
	.RemoveMenus = frame_remove_menus,
	.SetStatusText = frame_status,
	.EnableModeless = frame_modeless,
	.TranslateAccelerator = frame_key,
};

static HRESULT WINAPI target_status(IOleCommandTarget *iface, const GUID *group, ULONG count, OLECMD *commands, OLECMDTEXT *text)
{
	const page *self = from_target(iface);
	IOleCommandTarget *host;
	if (!self->control || FAILED(host_interface(self->control, &IID_IOleCommandTarget, (void **)&host)))
		return group ? OLECMDERR_E_UNKNOWNGROUP : OLECMDERR_E_NOTSUPPORTED;
	const HRESULT status = IOleCommandTarget_QueryStatus(host, group, count, commands, text);
	IOleCommandTarget_Release(host);
	return status;
}

/* The page tells its container how far it is; whatever else it asks, such as what to do about an error of a script, is for the host. */
static HRESULT WINAPI target_exec(IOleCommandTarget *iface, const GUID *group, DWORD command, DWORD option, VARIANT *in, VARIANT *out)
{
	const page *self = from_target(iface);
	HRESULT status = group ? OLECMDERR_E_UNKNOWNGROUP : OLECMDERR_E_NOTSUPPORTED;
	IOleCommandTarget *host;
	if (!self->control)
		return status;
	if (!group && command == OLECMDID_SETTITLE && in && V_VT(in) == VT_BSTR) {
		set_title(self->control, V_BSTR(in));
		status = S_OK;
	} else if (!group && (command == OLECMDID_SETPROGRESSPOS || command == OLECMDID_SETPROGRESSMAX || command == OLECMDID_SETPROGRESSTEXT)) {
		status = S_OK;
	}
	if (SUCCEEDED(host_interface(self->control, &IID_IOleCommandTarget, (void **)&host))) {
		const HRESULT theirs = IOleCommandTarget_Exec(host, group, command, option, in, out);
		if (FAILED(status))
			status = theirs;
		IOleCommandTarget_Release(host);
	}
	return status;
}

static const IOleCommandTargetVtbl target_vtbl = {
	.QueryInterface = target_query,
	.AddRef = target_add_ref,
	.Release = target_release,
	.QueryStatus = target_status,
	.Exec = target_exec,
};

static HRESULT WINAPI services_service(IServiceProvider *iface, REFGUID service, REFIID iid, void **out)
{
	const page *self = from_services(iface);
	*out = NULL;
	return self->control ? IServiceProvider_QueryService(&self->control->IServiceProvider_iface, service, iid, out) : E_NOINTERFACE;
}

static const IServiceProviderVtbl services_vtbl = {
	.QueryInterface = services_query,
	.AddRef = services_add_ref,
	.Release = services_release,
	.QueryService = services_service,
};

static HRESULT WINAPI notify_changed(IPropertyNotifySink *iface, DISPID property)
{
	page *self = from_notify(iface);
	IHTMLDocument2 *document;
	BSTR state = NULL;
	if (property != DISPID_READYSTATE || !self->control || !self->document || self->opening)
		return S_OK;
	if (FAILED(IUnknown_QueryInterface(self->document, &IID_IHTMLDocument2, (void **)&document)))
		return S_OK;
	IHTMLDocument2_get_readyState(document, &state);
	IHTMLDocument2_Release(document);
	/* A host may go on to another page from within an event. */
	InterlockedIncrement(&self->refs);
	if (state && !lstrcmpiW(state, L"interactive"))
		announce(self->control);
	else if (state && !lstrcmpiW(state, L"complete"))
		complete(self->control);
	release(self);
	SysFreeString(state);
	return S_OK;
}

static HRESULT WINAPI notify_edit(IPropertyNotifySink *iface, DISPID property)
{
	return S_OK;
}

static const IPropertyNotifySinkVtbl notify_vtbl = {
	.QueryInterface = notify_query,
	.AddRef = notify_add_ref,
	.Release = notify_release,
	.OnChanged = notify_changed,
	.OnRequestEdit = notify_edit,
};

static HRESULT WINAPI ambient_count(IDispatch *iface, UINT *count)
{
	*count = 0;
	return S_OK;
}

static HRESULT WINAPI ambient_info(IDispatch *iface, UINT index, LCID locale, ITypeInfo **out)
{
	*out = NULL;
	return DISP_E_BADINDEX;
}

static HRESULT WINAPI ambient_names(IDispatch *iface, REFIID iid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids)
{
	return DISP_E_UNKNOWNNAME;
}

static HRESULT WINAPI ambient_invoke(IDispatch *iface, DISPID member, REFIID iid, LCID locale, WORD flags, DISPPARAMS *parameters, VARIANT *result,
	EXCEPINFO *exception, UINT *argument)
{
	const page *self = from_ambient(iface);
	IDispatch *host;
	if (!self->control || !result)
		return DISP_E_MEMBERNOTFOUND;
	if (member == DISPID_AMBIENT_SILENT || member == DISPID_AMBIENT_OFFLINEIFNOTCONNECTED) {
		V_VT(result) = VT_BOOL;
		V_BOOL(result) = member == DISPID_AMBIENT_SILENT ? self->control->silent : self->control->offline;
		if (V_BOOL(result))
			return S_OK;
	}
	if (FAILED(host_interface(self->control, &IID_IDispatch, (void **)&host)))
		return DISP_E_MEMBERNOTFOUND;
	const HRESULT status = IDispatch_Invoke(host, member, iid, locale, flags, parameters, result, exception, argument);
	IDispatch_Release(host);
	return status;
}

static const IDispatchVtbl ambient_vtbl = {
	.QueryInterface = ambient_query,
	.AddRef = ambient_add_ref,
	.Release = ambient_release,
	.GetTypeInfoCount = ambient_count,
	.GetTypeInfo = ambient_info,
	.GetIDsOfNames = ambient_names,
	.Invoke = ambient_invoke,
};

static page *page_create(browser *control)
{
	page *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*self));
	IOleObject *object;
	IConnectionPointContainer *container;
	if (!self)
		return NULL;
	self->IOleClientSite_iface.lpVtbl = &site_vtbl;
	self->IOleInPlaceSite_iface.lpVtbl = &place_vtbl;
	self->IOleInPlaceFrame_iface.lpVtbl = &frame_vtbl;
	self->IOleCommandTarget_iface.lpVtbl = &target_vtbl;
	self->IServiceProvider_iface.lpVtbl = &services_vtbl;
	self->IPropertyNotifySink_iface.lpVtbl = &notify_vtbl;
	self->IDispatch_iface.lpVtbl = &ambient_vtbl;
	self->refs = 1;
	if (FAILED(CoCreateInstance(&CLSID_HTMLDocument, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&self->document)) || !self->document) {
		release(self);
		return NULL;
	}
	self->control = control;
	if (SUCCEEDED(IUnknown_QueryInterface(self->document, &IID_IOleObject, (void **)&object))) {
		IOleObject_SetClientSite(object, &self->IOleClientSite_iface);
		IOleObject_Release(object);
	}
	if (SUCCEEDED(IUnknown_QueryInterface(self->document, &IID_IConnectionPointContainer, (void **)&container))) {
		if (SUCCEEDED(IConnectionPointContainer_FindConnectionPoint(container, &IID_IPropertyNotifySink, &self->point)))
			IConnectionPoint_Advise(self->point, (IUnknown *)&self->IPropertyNotifySink_iface, &self->cookie);
		IConnectionPointContainer_Release(container);
	}
	return self;
}

HRESULT page_query(browser *control, REFIID iid, void **out)
{
	*out = NULL;
	return control->shown ? IUnknown_QueryInterface(control->shown->document, iid, out) : E_NOINTERFACE;
}

HRESULT page_load(browser *control, const WCHAR *address, const VARIANT *data, const VARIANT *headers)
{
	page_close(control);
	page *self = control->shown = page_create(control);
	IPersistStreamInit *empty;
	IPersistMoniker *persist;
	IMoniker *moniker = NULL;
	IBindCtx *context = NULL;
	HRESULT status;
	if (!self)
		return REGDB_E_CLASSNOTREG;
	/* The empty page is there at once: hosts write into it without waiting for the message loop. */
	if (!lstrcmpiW(address, L"about:blank")) {
		status = page_query(control, &IID_IPersistStreamInit, (void **)&empty);
		if (SUCCEEDED(status)) {
			/* Its state goes to the sinks from the message loop, as a page's does. */
			self->opening = TRUE;
			status = IPersistStreamInit_InitNew(empty);
			self->opening = FALSE;
			IPersistStreamInit_Release(empty);
		}
	} else if (SUCCEEDED(status = CreateURLMonikerEx(NULL, address, &moniker, URL_MK_UNIFORM))) {
		if (SUCCEEDED(status = request_context(data, headers, &context)) && SUCCEEDED(status = page_query(control, &IID_IPersistMoniker, (void **)&persist))) {
			status = IPersistMoniker_Load(persist, FALSE, moniker, context, STGM_READ);
			IPersistMoniker_Release(persist);
		}
		if (context)
			IBindCtx_Release(context);
		IMoniker_Release(moniker);
	}
	if (control->window && control->shown == self)
		page_show(control, control->ui_active);
	return status;
}

static IHTMLWindow2 *page_window(browser *control)
{
	IHTMLDocument2 *document;
	IHTMLWindow2 *window = NULL;
	if (FAILED(page_query(control, &IID_IHTMLDocument2, (void **)&document)))
		return NULL;
	if (FAILED(IHTMLDocument2_get_parentWindow(document, &window)))
		window = NULL;
	IHTMLDocument2_Release(document);
	return window;
}

BOOL page_run(browser *control, const WCHAR *script)
{
	IHTMLWindow2 *window = page_window(control);
	VARIANT result;
	if (!window)
		return FALSE;
	BSTR code = SysAllocString(script), language = SysAllocString(L"JScript");
	VariantInit(&result);
	if (code) {
		UrlUnescapeW(code, NULL, NULL, URL_UNESCAPE_INPLACE);
		IHTMLWindow2_execScript(window, code, language, &result);
	}
	VariantClear(&result);
	SysFreeString(language);
	SysFreeString(code);
	IHTMLWindow2_Release(window);
	return TRUE;
}

BOOL page_go(browser *control, const WCHAR *address)
{
	IHTMLWindow2 *window = page_window(control);
	if (!window)
		return FALSE;
	BSTR text = SysAllocString(address);
	const HRESULT status = IHTMLWindow2_navigate(window, text);
	SysFreeString(text);
	IHTMLWindow2_Release(window);
	return SUCCEEDED(status);
}

void page_show(browser *control, BOOL keys)
{
	IOleObject *object;
	RECT client;
	if (!control->window || FAILED(page_query(control, &IID_IOleObject, (void **)&object)))
		return;
	GetClientRect(control->window, &client);
	IOleObject_DoVerb(object, keys ? OLEIVERB_UIACTIVATE : OLEIVERB_INPLACEACTIVATE, NULL, &control->shown->IOleClientSite_iface, 0, control->window,
		&client);
	IOleObject_Release(object);
}

void page_move(browser *control)
{
	IOleInPlaceObject *object;
	RECT client;
	if (!control->window || FAILED(page_query(control, &IID_IOleInPlaceObject, (void **)&object)))
		return;
	GetClientRect(control->window, &client);
	IOleInPlaceObject_SetObjectRects(object, &client, &client);
	IOleInPlaceObject_Release(object);
}

void page_hide(browser *control)
{
	IOleInPlaceObject *object;
	if (FAILED(page_query(control, &IID_IOleInPlaceObject, (void **)&object)))
		return;
	IOleInPlaceObject_InPlaceDeactivate(object);
	IOleInPlaceObject_Release(object);
}

void page_close(browser *control)
{
	page *self = control->shown;
	IOleObject *object;
	if (!self)
		return;
	control->shown = NULL;
	if (self->point) {
		IConnectionPoint_Unadvise(self->point, self->cookie);
		IConnectionPoint_Release(self->point);
	}
	if (SUCCEEDED(IUnknown_QueryInterface(self->document, &IID_IOleObject, (void **)&object))) {
		IOleObject_Close(object, OLECLOSE_NOSAVE);
		IOleObject_SetClientSite(object, NULL);
		IOleObject_Release(object);
	}
	self->control = NULL;
	IUnknown_Release(self->document);
	self->document = NULL;
	release(self);
}
