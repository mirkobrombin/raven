/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the document as an object other programs embed. It is loaded through the interfaces of persistence, shown in place in a
 * window of the program, and takes its commands. */
#include "page.h"
#include <objsafe.h>
#include <docobj.h>

static document *of(const void *face) { return (document *)owner_of(face); }

#define COMMON(name) (void *)face_QueryInterface, (void *)face_AddRef, (void *)face_Release

/* ---- what the program offers ---- */

HRESULT site_service(document *page, REFGUID service, REFIID riid, void **out)
{
	IServiceProvider *services;
	HRESULT status = E_NOINTERFACE;
	*out = NULL;
	while (page->outer)
		page = page->outer;
	if (page->host_ui && SUCCEEDED(IDocHostUIHandler_QueryInterface(page->host_ui, &IID_IServiceProvider, (void **)&services))) {
		status = IServiceProvider_QueryService(services, service, riid, out);
		IServiceProvider_Release(services);
	}
	if (FAILED(status) && page->site && SUCCEEDED(IOleClientSite_QueryInterface(page->site, &IID_IServiceProvider, (void **)&services))) {
		status = IServiceProvider_QueryService(services, service, riid, out);
		IServiceProvider_Release(services);
	}
	if (SUCCEEDED(status) && !*out)
		status = E_NOINTERFACE;
	return status;
}

HRESULT give_external(VARIANT *out, document *page)
{
	IDispatch *made = NULL;
	while (page->outer)
		page = page->outer;
	if (page->host_ui && SUCCEEDED(IDocHostUIHandler_GetExternal(page->host_ui, &made)) && made) {
		out->vt = VT_DISPATCH;
		out->pdispVal = made;
		return S_OK;
	}
	return give_object(out, NULL);
}

void show_status(document *page, const WCHAR *text)
{
	while (page->outer)
		page = page->outer;
	if (page->place_frame)
		IOleInPlaceFrame_SetStatusText(page->place_frame, text ? text : L"");
}

static IOleCommandTarget *program_commands(document *page)
{
	IOleCommandTarget *target = NULL;
	if (page->site && FAILED(IOleClientSite_QueryInterface(page->site, &IID_IOleCommandTarget, (void **)&target)))
		target = NULL;
	return target;
}

static void tell_program(document *page, DWORD command, VARIANT *value)
{
	IOleCommandTarget *const target = page->outer ? NULL : program_commands(page);
	if (!target)
		return;
	IOleCommandTarget_Exec(target, NULL, command, OLECMDEXECOPT_DONTPROMPTUSER, value, NULL);
	IOleCommandTarget_Release(target);
}

void ole_navigated(document *page)
{
	VARIANT title;
	if (page->outer)
		return;
	if (SUCCEEDED(object_read(&page->base.base, MEMBER_title, &title))) {
		if (page->view->dialog && *title.bstrVal)
			SetWindowTextW(page->view->dialog, title.bstrVal);
		tell_program(page, OLECMDID_SETTITLE, &title);
		VariantClear(&title);
	}
}

void ole_ready(document *page)
{
	VARIANT value;
	if (page->outer)
		return;
	give_number(&value, 0);
	tell_program(page, OLECMDID_SETPROGRESSPOS, &value);
	tell_program(page, OLECMDID_HTTPEQUIV_DONE, NULL);
	if (page->advise)
		IOleAdviseHolder_SendOnRename(page->advise, page->moniker);
}

/* ---- in place ---- */

static void release_place(document *page)
{
	if (page->place_frame)
		IOleInPlaceFrame_Release(page->place_frame);
	if (page->place_window)
		IOleInPlaceUIWindow_Release(page->place_window);
	page->place_frame = NULL;
	page->place_window = NULL;
}

static IOleInPlaceActiveObject *active_face(document *page)
{
	IOleInPlaceActiveObject *active = NULL;
	object_query(&page->base.base, &IID_IOleInPlaceActiveObject, (void **)&active);
	return active;
}

static void set_active(document *page, BOOL active)
{
	IOleInPlaceActiveObject *const own = active ? active_face(page) : NULL;
	if (page->place_frame)
		IOleInPlaceFrame_SetActiveObject(page->place_frame, own, NULL);
	if (page->place_window)
		IOleInPlaceUIWindow_SetActiveObject(page->place_window, own, NULL);
	if (own)
		IOleInPlaceActiveObject_Release(own);
}

static HRESULT activate_in_place(document *page, const RECT *box)
{
	OLEINPLACEFRAMEINFO info = {sizeof info};
	RECT place = {0}, clip = {0};
	HWND parent = NULL;
	HRESULT status;
	if (page->in_place)
		return S_OK;
	if (!page->place && page->site)
		IOleClientSite_QueryInterface(page->site, &IID_IOleInPlaceSite, (void **)&page->place);
	if (!page->place)
		return E_FAIL;
	if (IOleInPlaceSite_CanInPlaceActivate(page->place) != S_OK)
		return E_FAIL;
	if (FAILED(status = IOleInPlaceSite_GetWindow(page->place, &parent)))
		return status;
	page->in_place = TRUE;
	IOleInPlaceSite_OnInPlaceActivate(page->place);
	release_place(page);
	if (FAILED(status = IOleInPlaceSite_GetWindowContext(page->place, &page->place_frame, &page->place_window, &place, &clip, &info))) {
		page->in_place = FALSE;
		return status;
	}
	return show_view(page, parent, box && !IsRectEmpty(box) ? box : &place);
}

static HRESULT activate_keys(document *page)
{
	HRESULT status = activate_in_place(page, NULL);
	IOleInPlaceActiveObject *own;
	IOleCommandTarget *commands = NULL;
	if (FAILED(status) || page->ui_active)
		return status;
	page->ui_active = TRUE;
	IOleInPlaceSite_OnUIActivate(page->place);
	if (page->window && GetFocus() != page->window && !IsChild(page->window, GetFocus()))
		SetFocus(page->window);
	set_active(page, TRUE);
	if (page->host_ui && (own = active_face(page))) {
		object_query(&page->base.base, &IID_IOleCommandTarget, (void **)&commands);
		IDocHostUIHandler_ShowUI(page->host_ui, DOCHOSTUITYPE_BROWSE, own, commands, page->place_frame, page->place_window);
		if (commands)
			IOleCommandTarget_Release(commands);
		IOleInPlaceActiveObject_Release(own);
	}
	return S_OK;
}

void ole_activate(document *page)
{
	while (page->outer)
		page = page->outer;
	if (page->in_place)
		activate_keys(page);
}

static HRESULT leave_keys(document *page)
{
	if (!page->ui_active)
		return S_OK;
	page->ui_active = FALSE;
	set_active(page, FALSE);
	if (page->host_ui)
		IDocHostUIHandler_HideUI(page->host_ui);
	if (page->place)
		IOleInPlaceSite_OnUIDeactivate(page->place, FALSE);
	return S_OK;
}

static HRESULT leave_place(document *page)
{
	if (!page->in_place)
		return S_OK;
	leave_keys(page);
	page->in_place = FALSE;
	hide_view(page);
	release_place(page);
	if (page->place) {
		IOleInPlaceSite *const place = page->place;
		page->place = NULL;
		IOleInPlaceSite_OnInPlaceDeactivate(place);
		IOleInPlaceSite_Release(place);
	}
	return S_OK;
}

static void drop_site(document *page)
{
	leave_place(page);
	if (page->host_ui)
		IDocHostUIHandler_Release(page->host_ui);
	if (page->site)
		IOleClientSite_Release(page->site);
	page->host_ui = NULL;
	page->site = NULL;
}

void close_ole(document *page)
{
	drop_site(page);
	if (page->advise)
		IOleAdviseHolder_Release(page->advise);
	if (page->view_sink)
		IAdviseSink_Release(page->view_sink);
	if (page->moniker)
		IMoniker_Release(page->moniker);
	page->advise = NULL;
	page->view_sink = NULL;
	page->moniker = NULL;
	drop_selection(page);
}

/* ---- IOleObject ---- */

static HRESULT WINAPI ole_SetClientSite(IOleObject *face, IOleClientSite *site)
{
	document *const page = of(face);
	if (site == page->site)
		return S_OK;
	object_add(&page->base.base);
	drop_site(page);
	if ((page->site = site)) {
		IOleCommandTarget *commands;
		VARIANT value;
		IOleClientSite_AddRef(site);
		if (FAILED(IOleClientSite_QueryInterface(site, &IID_IDocHostUIHandler, (void **)&page->host_ui)))
			page->host_ui = NULL;
		if ((commands = program_commands(page))) {
			give_number(&value, 0);
			IOleCommandTarget_Exec(commands, NULL, OLECMDID_SETPROGRESSMAX, OLECMDEXECOPT_DONTPROMPTUSER, &value, NULL);
			IOleCommandTarget_Release(commands);
		}
	} else {
		/* Nobody shows it any more, and its scripts would keep it for ever. */
		close_timers(page->view);
		close_scripts(page);
	}
	object_drop(&page->base.base);
	return S_OK;
}

static HRESULT WINAPI ole_GetClientSite(IOleObject *face, IOleClientSite **out)
{
	if ((*out = of(face)->site))
		IOleClientSite_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI ole_SetHostNames(IOleObject *face, LPCOLESTR program, LPCOLESTR name) { return S_OK; }

static HRESULT WINAPI ole_Close(IOleObject *face, DWORD save)
{
	document *const page = of(face);
	object_add(&page->base.base);
	leave_place(page);
	close_timers(page->view);
	close_scripts(page);
	if (page->advise)
		IOleAdviseHolder_SendOnClose(page->advise);
	object_drop(&page->base.base);
	return S_OK;
}

static HRESULT WINAPI ole_SetMoniker(IOleObject *face, DWORD which, IMoniker *moniker) { return E_NOTIMPL; }
static HRESULT WINAPI ole_GetMoniker(IOleObject *face, DWORD assign, DWORD which, IMoniker **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI ole_InitFromData(IOleObject *face, IDataObject *data, BOOL creating, DWORD reserved) { return E_NOTIMPL; }
static HRESULT WINAPI ole_GetClipboardData(IOleObject *face, DWORD reserved, IDataObject **out) { return *out = NULL, E_NOTIMPL; }

static HRESULT WINAPI ole_DoVerb(IOleObject *face, LONG verb, LPMSG message, IOleClientSite *site, LONG index, HWND parent, LPCRECT box)
{
	document *const page = of(face);
	IOleDocumentSite *shows;
	IOleDocumentView *view;
	HRESULT status = E_FAIL;
	switch (verb) {
	case OLEIVERB_HIDE:
		return leave_place(page);
	case OLEIVERB_PRIMARY:
	case OLEIVERB_SHOW:
	case OLEIVERB_UIACTIVATE:
	case OLEIVERB_INPLACEACTIVATE:
	case OLEIVERB_OPEN:
		break;
	default:
		return E_NOTIMPL;
	}
	/* A program for whole documents shows the view itself. */
	if (!page->in_place && page->site && SUCCEEDED(IOleClientSite_QueryInterface(page->site, &IID_IOleDocumentSite, (void **)&shows))) {
		if (SUCCEEDED(object_query(&page->base.base, &IID_IOleDocumentView, (void **)&view))) {
			status = IOleDocumentSite_ActivateMe(shows, view);
			IOleDocumentView_Release(view);
		}
		IOleDocumentSite_Release(shows);
		if (SUCCEEDED(status))
			return status;
	}
	status = activate_in_place(page, box);
	return SUCCEEDED(status) && verb != OLEIVERB_INPLACEACTIVATE ? activate_keys(page) : status;
}

static HRESULT WINAPI ole_EnumVerbs(IOleObject *face, IEnumOLEVERB **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI ole_Update(IOleObject *face) { return S_OK; }
static HRESULT WINAPI ole_IsUpToDate(IOleObject *face) { return S_OK; }

static HRESULT WINAPI ole_GetUserClassID(IOleObject *face, CLSID *out)
{
	*out = CLSID_HTMLDocument;
	return S_OK;
}

static HRESULT WINAPI ole_GetUserType(IOleObject *face, DWORD form, LPOLESTR *out) { return OleRegGetUserType(&CLSID_HTMLDocument, form, out); }

static HRESULT WINAPI ole_SetExtent(IOleObject *face, DWORD aspect, SIZEL *size)
{
	document *const page = of(face);
	const HDC dc = GetDC(NULL);
	if (aspect == DVASPECT_CONTENT && !page->window)
		SetRect(&page->box, 0, 0, MulDiv(size->cx, GetDeviceCaps(dc, LOGPIXELSX), 2540), MulDiv(size->cy, GetDeviceCaps(dc, LOGPIXELSY), 2540));
	ReleaseDC(NULL, dc);
	page->stale = TRUE;
	return aspect == DVASPECT_CONTENT ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI ole_GetExtent(IOleObject *face, DWORD aspect, SIZEL *out)
{
	const HDC dc = GetDC(NULL);
	SIZE size;
	view_size(of(face), &size);
	out->cx = MulDiv(size.cx, 2540, GetDeviceCaps(dc, LOGPIXELSX));
	out->cy = MulDiv(size.cy, 2540, GetDeviceCaps(dc, LOGPIXELSY));
	ReleaseDC(NULL, dc);
	return aspect == DVASPECT_CONTENT ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI ole_Advise(IOleObject *face, IAdviseSink *sink, DWORD *out)
{
	document *const page = of(face);
	HRESULT status = page->advise ? S_OK : CreateOleAdviseHolder(&page->advise);
	return SUCCEEDED(status) ? IOleAdviseHolder_Advise(page->advise, sink, out) : status;
}

static HRESULT WINAPI ole_Unadvise(IOleObject *face, DWORD cookie)
{
	return of(face)->advise ? IOleAdviseHolder_Unadvise(of(face)->advise, cookie) : OLE_E_NOCONNECTION;
}

static HRESULT WINAPI ole_EnumAdvise(IOleObject *face, IEnumSTATDATA **out)
{
	*out = NULL;
	return of(face)->advise ? IOleAdviseHolder_EnumAdvise(of(face)->advise, out) : S_OK;
}

static HRESULT WINAPI ole_GetMiscStatus(IOleObject *face, DWORD aspect, DWORD *out)
{
	*out = OLEMISC_RECOMPOSEONRESIZE | OLEMISC_CANTLINKINSIDE | OLEMISC_INSIDEOUT | OLEMISC_ACTIVATEWHENVISIBLE | OLEMISC_SETCLIENTSITEFIRST |
		OLEMISC_SUPPORTSMULTILEVELUNDO;
	return S_OK;
}

static HRESULT WINAPI ole_SetColorScheme(IOleObject *face, LOGPALETTE *palette) { return E_NOTIMPL; }

static const IOleObjectVtbl ole_methods = {COMMON(IOleObject), ole_SetClientSite, ole_GetClientSite, ole_SetHostNames, ole_Close, ole_SetMoniker,
	ole_GetMoniker, ole_InitFromData, ole_GetClipboardData, ole_DoVerb, ole_EnumVerbs, ole_Update, ole_IsUpToDate, ole_GetUserClassID,
	ole_GetUserType, ole_SetExtent, ole_GetExtent, ole_Advise, ole_Unadvise, ole_EnumAdvise, ole_GetMiscStatus, ole_SetColorScheme};
const face face_ole_object = {&IID_IOleObject, &ole_methods};

/* ---- IOleDocument and IOleDocumentView ---- */

static HRESULT WINAPI view_SetInPlaceSite(IOleDocumentView *face, IOleInPlaceSite *site)
{
	document *const page = of(face);
	leave_place(page);
	if (page->place)
		IOleInPlaceSite_Release(page->place);
	if ((page->place = site))
		IOleInPlaceSite_AddRef(site);
	return S_OK;
}

static HRESULT WINAPI doc_CreateView(IOleDocument *face, IOleInPlaceSite *site, IStream *stream, DWORD reserved, IOleDocumentView **out)
{
	document *const page = of(face);
	HRESULT status = object_query(&page->base.base, &IID_IOleDocumentView, (void **)out);
	if (SUCCEEDED(status) && site)
		status = IOleDocumentView_SetInPlaceSite(*out, site);
	return status;
}

static HRESULT WINAPI doc_GetDocMiscStatus(IOleDocument *face, DWORD *out)
{
	*out = DOCMISC_CANTOPENEDIT;
	return S_OK;
}

static HRESULT WINAPI doc_EnumViews(IOleDocument *face, IEnumOleDocumentViews **list, IOleDocumentView **out)
{
	*list = NULL;
	return object_query(&of(face)->base.base, &IID_IOleDocumentView, (void **)out);
}

static const IOleDocumentVtbl doc_methods = {COMMON(IOleDocument), doc_CreateView, doc_GetDocMiscStatus, doc_EnumViews};
const face face_ole_document = {&IID_IOleDocument, &doc_methods};

static HRESULT WINAPI view_GetInPlaceSite(IOleDocumentView *face, IOleInPlaceSite **out)
{
	if ((*out = of(face)->place))
		IOleInPlaceSite_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI view_GetDocument(IOleDocumentView *face, IUnknown **out) { return object_query(owner_of(face), &IID_IUnknown, (void **)out); }

static HRESULT WINAPI view_SetRect(IOleDocumentView *face, LPRECT box)
{
	document *const page = of(face);
	if (page->window)
		SetWindowPos(page->window, NULL, box->left, box->top, box->right - box->left, box->bottom - box->top, SWP_NOZORDER | SWP_NOACTIVATE);
	else
		page->box = *box;
	return S_OK;
}

static HRESULT WINAPI view_GetRect(IOleDocumentView *face, LPRECT out)
{
	document *const page = of(face);
	*out = page->box;
	if (page->window) {
		GetWindowRect(page->window, out);
		MapWindowPoints(NULL, GetParent(page->window), (POINT *)out, 2);
	}
	return S_OK;
}

static HRESULT WINAPI view_SetRectComplex(IOleDocumentView *face, LPRECT box, LPRECT across, LPRECT down, LPRECT corner) { return E_NOTIMPL; }

static HRESULT WINAPI view_Show(IOleDocumentView *face, BOOL shown)
{
	document *const page = of(face);
	if (!shown) {
		leave_keys(page);
		if (page->window)
			ShowWindow(page->window, SW_HIDE);
		return S_OK;
	}
	if (page->window)
		ShowWindow(page->window, SW_SHOW);
	return activate_in_place(page, NULL);
}

static HRESULT WINAPI view_UIActivate(IOleDocumentView *face, BOOL active) { return active ? activate_keys(of(face)) : leave_keys(of(face)); }
static HRESULT WINAPI view_Open(IOleDocumentView *face) { return E_NOTIMPL; }

static HRESULT WINAPI view_CloseView(IOleDocumentView *face, DWORD reserved)
{
	return leave_place(of(face));
}

static HRESULT WINAPI view_SaveViewState(IOleDocumentView *face, IStream *stream) { return E_NOTIMPL; }
static HRESULT WINAPI view_ApplyViewState(IOleDocumentView *face, IStream *stream) { return E_NOTIMPL; }
static HRESULT WINAPI view_Clone(IOleDocumentView *face, IOleInPlaceSite *site, IOleDocumentView **out) { return *out = NULL, E_NOTIMPL; }

static const IOleDocumentViewVtbl view_methods = {COMMON(IOleDocumentView), view_SetInPlaceSite, view_GetInPlaceSite, view_GetDocument, view_SetRect,
	view_GetRect, view_SetRectComplex, view_Show, view_UIActivate, view_Open, view_CloseView, view_SaveViewState, view_ApplyViewState, view_Clone};
const face face_ole_document_view = {&IID_IOleDocumentView, &view_methods};

/* ---- in place, as an object and as the active one ---- */

static HRESULT WINAPI place_GetWindow(IOleInPlaceObject *face, HWND *out)
{
	*out = of(face)->window;
	return *out ? S_OK : E_FAIL;
}

static HRESULT WINAPI place_ContextSensitiveHelp(IOleInPlaceObject *face, BOOL enter) { return E_NOTIMPL; }
static HRESULT WINAPI place_InPlaceDeactivate(IOleInPlaceObject *face) { return leave_place(of(face)); }
static HRESULT WINAPI place_UIDeactivate(IOleInPlaceObject *face) { return leave_keys(of(face)); }

static HRESULT WINAPI place_SetObjectRects(IOleInPlaceObject *face, LPCRECT box, LPCRECT clip)
{
	RECT own = *box;
	document *const page = of(face);
	if (page->window)
		SetWindowPos(page->window, NULL, own.left, own.top, own.right - own.left, own.bottom - own.top, SWP_NOZORDER | SWP_NOACTIVATE);
	return S_OK;
}

static HRESULT WINAPI place_ReactivateAndUndo(IOleInPlaceObject *face) { return INPLACE_E_NOTUNDOABLE; }

static const IOleInPlaceObjectVtbl place_methods = {COMMON(IOleInPlaceObject), place_GetWindow, place_ContextSensitiveHelp, place_InPlaceDeactivate,
	place_UIDeactivate, place_SetObjectRects, place_ReactivateAndUndo};
const face face_ole_in_place = {&IID_IOleInPlaceObject, &place_methods};
/* The part both interfaces of windows begin with. */
const face face_ole_window = {&IID_IOleWindow, &place_methods};

static HRESULT WINAPI active_GetWindow(IOleInPlaceActiveObject *face, HWND *out)
{
	*out = of(face)->window;
	return *out ? S_OK : E_FAIL;
}

static HRESULT WINAPI active_ContextSensitiveHelp(IOleInPlaceActiveObject *face, BOOL enter) { return E_NOTIMPL; }

/* The page's windows take their keys themselves, so only those a dialog would keep for itself are sent on from here. */
static HRESULT WINAPI active_TranslateAccelerator(IOleInPlaceActiveObject *face, LPMSG message)
{
	document *const page = of(face);
	if (page->host_ui && IDocHostUIHandler_TranslateAccelerator(page->host_ui, message, &CGID_MSHTML, 0) == S_OK)
		return S_OK;
	if (!page->window || (message->hwnd != page->window && !IsChild(page->window, message->hwnd)) || message->message != WM_KEYDOWN)
		return S_FALSE;
	switch (message->wParam) {
	case VK_TAB: case VK_RETURN: case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_PRIOR: case VK_NEXT: case VK_HOME: case VK_END:
	case VK_BACK: case VK_DELETE:
		TranslateMessage(message);
		DispatchMessageW(message);
		return S_OK;
	}
	return S_FALSE;
}

static HRESULT WINAPI active_OnFrameWindowActivate(IOleInPlaceActiveObject *face, BOOL active)
{
	document *const page = of(face);
	if (page->host_ui)
		IDocHostUIHandler_OnFrameWindowActivate(page->host_ui, active);
	return S_OK;
}

static HRESULT WINAPI active_OnDocWindowActivate(IOleInPlaceActiveObject *face, BOOL active) { return S_OK; }

static HRESULT WINAPI active_ResizeBorder(IOleInPlaceActiveObject *face, LPCRECT border, IOleInPlaceUIWindow *window, BOOL frame) { return S_OK; }
static HRESULT WINAPI active_EnableModeless(IOleInPlaceActiveObject *face, BOOL enable) { return S_OK; }

static const IOleInPlaceActiveObjectVtbl active_methods = {COMMON(IOleInPlaceActiveObject), active_GetWindow, active_ContextSensitiveHelp,
	active_TranslateAccelerator, active_OnFrameWindowActivate, active_OnDocWindowActivate, active_ResizeBorder, active_EnableModeless};
const face face_ole_active = {&IID_IOleInPlaceActiveObject, &active_methods};

/* ---- commands ---- */

static const struct {
	DWORD id;
	const WCHAR *name;
} commands[] = {{OLECMDID_COPY, L"Copy"}, {OLECMDID_CUT, L"Cut"}, {OLECMDID_PASTE, L"Paste"}, {OLECMDID_SELECTALL, L"SelectAll"},
	{OLECMDID_REFRESH, L"Refresh"}, {OLECMDID_STOP, L"Stop"}, {OLECMDID_PRINT, L"Print"}, {OLECMDID_UNDO, L"Undo"}, {OLECMDID_DELETE, L"Delete"}};
static const struct {
	DWORD id;
	const WCHAR *name;
} own_commands[] = {{IDM_COPY, L"Copy"}, {IDM_CUT, L"Cut"}, {IDM_PASTE, L"Paste"}, {IDM_SELECTALL, L"SelectAll"}, {IDM_REFRESH, L"Refresh"},
	{IDM_STOP, L"Stop"}, {IDM_PRINT, L"Print"}, {IDM_UNDO, L"Undo"}, {IDM_DELETE, L"Delete"}};

static const WCHAR *command_name(const GUID *group, DWORD id)
{
	int index;
	if (!group) {
		for (index = 0; index < ARRAYSIZE(commands); ++index)
			if (commands[index].id == id)
				return commands[index].name;
	} else if (IsEqualGUID(group, &CGID_MSHTML)) {
		for (index = 0; index < ARRAYSIZE(own_commands); ++index)
			if (own_commands[index].id == id)
				return own_commands[index].name;
	}
	return NULL;
}

static HRESULT WINAPI commands_QueryStatus(IOleCommandTarget *face, const GUID *group, ULONG count, OLECMD list[], OLECMDTEXT *text)
{
	ULONG index;
	if (group && !IsEqualGUID(group, &CGID_MSHTML))
		return OLECMDERR_E_UNKNOWNGROUP;
	for (index = 0; index < count; ++index)
		list[index].cmdf = command_name(group, list[index].cmdID) ? OLECMDF_SUPPORTED | OLECMDF_ENABLED : 0;
	if (text) {
		text->cwActual = 0;
		if (text->cwBuf)
			text->rgwz[0] = 0;
	}
	return S_OK;
}

static HRESULT WINAPI commands_Exec(IOleCommandTarget *face, const GUID *group, DWORD id, DWORD how, VARIANT *in, VARIANT *out)
{
	document *const page = of(face);
	const WCHAR *const name = command_name(group, id);
	VARIANT args[1], done;
	HRESULT status;
	if (group && !IsEqualGUID(group, &CGID_MSHTML) && !IsEqualGUID(group, &CGID_Explorer) && !IsEqualGUID(group, &CGID_DocHostCommandHandler))
		return OLECMDERR_E_UNKNOWNGROUP;
	/* The size of the letters and the zoom are asked for by many programs, and always say the usual one. */
	if (!group && (id == OLECMDID_OPTICAL_ZOOM || id == OLECMDID_ZOOM)) {
		if (out)
			give_number(out, id == OLECMDID_ZOOM ? 2 : 100);
		return S_OK;
	}
	if (!name)
		return OLECMDERR_E_NOTSUPPORTED;
	give_text(args, name);
	status = object_call(&page->base.base, MEMBER_execCommand, args, 1, &done);
	VariantClear(args);
	return FAILED(status) || !flag_of(&done) ? OLECMDERR_E_DISABLED : S_OK;
}

static const IOleCommandTargetVtbl command_methods = {COMMON(IOleCommandTarget), commands_QueryStatus, commands_Exec};
const face face_command_target = {&IID_IOleCommandTarget, &command_methods};

/* ---- persistence ---- */

static HRESULT WINAPI class_of(void *face, CLSID *out)
{
	*out = CLSID_HTMLDocument;
	return S_OK;
}

static HRESULT save_markup(document *page, IStream *to)
{
	builder text = {0};
	char *bytes;
	HRESULT status = E_OUTOFMEMORY;
	settle(page);
	write_markup(&page->base, TRUE, &text);
	if ((bytes = narrow(text.text ? text.text : L"", -1))) {
		status = IStream_Write(to, bytes, lstrlenA(bytes), NULL);
		release_memory(bytes);
	}
	release_memory(text.text);
	return status;
}

static HRESULT WINAPI moniker_IsDirty(IPersistMoniker *face) { return S_FALSE; }

static HRESULT WINAPI moniker_Load(IPersistMoniker *face, BOOL available, IMoniker *moniker, IBindCtx *context, DWORD mode)
{
	document *const page = of(face);
	IOleClientSite *site = NULL;
	IUnknown *kept = NULL;
	/* The browser may give its site along with the address. */
	if (!page->site && context && SUCCEEDED(IBindCtx_GetObjectParam(context, (LPOLESTR)L"{d4db6850-5385-11d0-89e9-00a0c90a90ac}", &kept)) && kept) {
		if (SUCCEEDED(IUnknown_QueryInterface(kept, &IID_IOleClientSite, (void **)&site))) {
			IOleObject *own;
			if (SUCCEEDED(object_query(&page->base.base, &IID_IOleObject, (void **)&own))) {
				IOleObject_SetClientSite(own, site);
				IOleObject_Release(own);
			}
			IOleClientSite_Release(site);
		}
		IUnknown_Release(kept);
	}
	return load_moniker(page, moniker, context);
}

static HRESULT WINAPI moniker_Save(IPersistMoniker *face, IMoniker *moniker, IBindCtx *context, BOOL remember) { return E_NOTIMPL; }
static HRESULT WINAPI moniker_SaveCompleted(IPersistMoniker *face, IMoniker *moniker, IBindCtx *context) { return E_NOTIMPL; }

static HRESULT WINAPI moniker_GetCurMoniker(IPersistMoniker *face, IMoniker **out)
{
	document *const page = of(face);
	if (!page->moniker && page->address)
		CreateURLMonikerEx(NULL, page->address, &page->moniker, URL_MK_UNIFORM);
	if ((*out = page->moniker))
		IMoniker_AddRef(*out);
	return *out ? S_OK : E_UNEXPECTED;
}

static const IPersistMonikerVtbl moniker_methods = {COMMON(IPersistMoniker), (void *)class_of, moniker_IsDirty, moniker_Load, moniker_Save,
	moniker_SaveCompleted, moniker_GetCurMoniker};
const face face_persist_moniker = {&IID_IPersistMoniker, &moniker_methods};

static HRESULT WINAPI file_IsDirty(IPersistFile *face) { return S_FALSE; }

static HRESULT WINAPI file_Load(IPersistFile *face, LPCOLESTR name, DWORD mode)
{
	WCHAR address[2100];
	DWORD length = ARRAYSIZE(address);
	const HRESULT status = UrlCreateFromPathW(name, address, &length, 0);
	return FAILED(status) ? status : load_address(of(face), address, NULL);
}

static HRESULT WINAPI file_Save(IPersistFile *face, LPCOLESTR name, BOOL remember)
{
	IStream *stream;
	HRESULT status = name ? SHCreateStreamOnFileW(name, STGM_CREATE | STGM_WRITE, &stream) : E_INVALIDARG;
	if (SUCCEEDED(status)) {
		status = save_markup(of(face), stream);
		IStream_Release(stream);
	}
	return status;
}

static HRESULT WINAPI file_SaveCompleted(IPersistFile *face, LPCOLESTR name) { return S_OK; }

static HRESULT WINAPI file_GetCurFile(IPersistFile *face, LPOLESTR *out)
{
	WCHAR path[MAX_PATH];
	DWORD length = ARRAYSIZE(path);
	*out = NULL;
	return of(face)->address && SUCCEEDED(PathCreateFromUrlW(of(face)->address, path, &length, 0)) ? SHStrDupW(path, out) : E_UNEXPECTED;
}

static const IPersistFileVtbl file_methods = {COMMON(IPersistFile), (void *)class_of, file_IsDirty, file_Load, file_Save, file_SaveCompleted, file_GetCurFile};
const face face_persist_file = {&IID_IPersistFile, &file_methods};

static HRESULT WINAPI stream_IsDirty(IPersistStreamInit *face) { return S_FALSE; }
static HRESULT WINAPI stream_Load(IPersistStreamInit *face, IStream *from) { return load_stream(of(face), from); }
static HRESULT WINAPI stream_Save(IPersistStreamInit *face, IStream *to, BOOL clean) { return save_markup(of(face), to); }

static HRESULT WINAPI stream_GetSizeMax(IPersistStreamInit *face, ULARGE_INTEGER *out)
{
	builder text = {0};
	write_markup(&of(face)->base, TRUE, &text);
	out->QuadPart = text.length * 3ull;
	release_memory(text.text);
	return S_OK;
}

static HRESULT WINAPI stream_InitNew(IPersistStreamInit *face)
{
	load_text(of(face), L"<html><head></head><body></body></html>", L"about:blank");
	return S_OK;
}

static const IPersistStreamInitVtbl stream_methods = {COMMON(IPersistStreamInit), (void *)class_of, stream_IsDirty, stream_Load, stream_Save,
	stream_GetSizeMax, stream_InitNew};
const face face_persist_stream = {&IID_IPersistStreamInit, &stream_methods};

/* ---- drawing without a window ---- */

static HRESULT WINAPI draw_Draw(IViewObject2 *face, DWORD aspect, LONG index, void *more, DVTARGETDEVICE *device, HDC target, HDC dc, LPCRECTL box,
	LPCRECTL window, BOOL (WINAPI *go_on)(ULONG_PTR), ULONG_PTR context)
{
	const RECT place = {box->left, box->top, box->right, box->bottom};
	if (aspect != DVASPECT_CONTENT)
		return DV_E_DVASPECT;
	draw_page(of(face), dc, &place, &place);
	return S_OK;
}

static HRESULT WINAPI draw_GetColorSet(IViewObject2 *face, DWORD aspect, LONG index, void *more, DVTARGETDEVICE *device, HDC target, LOGPALETTE **out)
{
	return *out = NULL, E_NOTIMPL;
}

static HRESULT WINAPI draw_Freeze(IViewObject2 *face, DWORD aspect, LONG index, void *more, DWORD *out) { return E_NOTIMPL; }
static HRESULT WINAPI draw_Unfreeze(IViewObject2 *face, DWORD id) { return E_NOTIMPL; }

static HRESULT WINAPI draw_SetAdvise(IViewObject2 *face, DWORD aspects, DWORD flags, IAdviseSink *sink)
{
	document *const page = of(face);
	if (page->view_sink)
		IAdviseSink_Release(page->view_sink);
	if ((page->view_sink = sink))
		IAdviseSink_AddRef(sink);
	return S_OK;
}

static HRESULT WINAPI draw_GetAdvise(IViewObject2 *face, DWORD *aspects, DWORD *flags, IAdviseSink **out)
{
	if (aspects)
		*aspects = DVASPECT_CONTENT;
	if (flags)
		*flags = 0;
	if (out && (*out = of(face)->view_sink))
		IAdviseSink_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI draw_GetExtent(IViewObject2 *face, DWORD aspect, LONG index, DVTARGETDEVICE *device, SIZEL *out)
{
	IOleObject *own;
	HRESULT status = object_query(owner_of(face), &IID_IOleObject, (void **)&own);
	if (SUCCEEDED(status)) {
		status = IOleObject_GetExtent(own, aspect, out);
		IOleObject_Release(own);
	}
	return status;
}

static const IViewObject2Vtbl draw_methods = {COMMON(IViewObject2), (void *)draw_Draw, draw_GetColorSet, draw_Freeze, draw_Unfreeze, draw_SetAdvise,
	draw_GetAdvise, draw_GetExtent};
const face face_view_object = {&IID_IViewObject2, &draw_methods};

/* ---- the smaller ones ---- */

static HRESULT WINAPI control_GetControlInfo(IOleControl *face, CONTROLINFO *out) { return E_NOTIMPL; }
static HRESULT WINAPI control_OnMnemonic(IOleControl *face, MSG *message) { return E_NOTIMPL; }

static HRESULT WINAPI control_OnAmbientPropertyChange(IOleControl *face, DISPID id)
{
	page_changed(of(face));
	return S_OK;
}

static HRESULT WINAPI control_FreezeEvents(IOleControl *face, BOOL freeze) { return S_OK; }

static const IOleControlVtbl control_methods = {COMMON(IOleControl), control_GetControlInfo, control_OnMnemonic, control_OnAmbientPropertyChange,
	control_FreezeEvents};
const face face_ole_control = {&IID_IOleControl, &control_methods};

static HRESULT WINAPI safety_Get(IObjectSafety *face, REFIID riid, DWORD *supported, DWORD *enabled)
{
	*supported = INTERFACESAFE_FOR_UNTRUSTED_CALLER | INTERFACESAFE_FOR_UNTRUSTED_DATA | INTERFACE_USES_SECURITY_MANAGER;
	*enabled = of(face)->safety;
	return S_OK;
}

static HRESULT WINAPI safety_Set(IObjectSafety *face, REFIID riid, DWORD mask, DWORD enabled)
{
	of(face)->safety = (of(face)->safety & ~mask) | (enabled & mask);
	return S_OK;
}

static const IObjectSafetyVtbl safety_methods = {COMMON(IObjectSafety), safety_Get, safety_Set};
const face face_object_safety = {&IID_IObjectSafety, &safety_methods};

/* A document and its window both answer for services, from the page and then from the program. */
static HRESULT WINAPI services_QueryService(IServiceProvider *face, REFGUID service, REFIID riid, void **out)
{
	object *const self = owner_of(face);
	document *const page = self->kind == &document_class ? (document *)self : ((window *)self)->page;
	*out = NULL;
	if (IsEqualGUID(service, &SID_SHTMLWindow) || IsEqualGUID(service, &IID_IHTMLWindow2))
		return object_query(&page->view->base, riid, out);
	if (IsEqualGUID(service, &IID_IInternetHostSecurityManager))
		return host_manager_create(page, riid, out);
	return site_service(page, service, riid, out);
}

static const IServiceProviderVtbl services_methods = {COMMON(IServiceProvider), services_QueryService};
const face face_service_provider = {&IID_IServiceProvider, &services_methods};

static HRESULT WINAPI container_ParseDisplayName(IOleContainer *face, IBindCtx *context, LPOLESTR name, ULONG *eaten, IMoniker **out)
{
	return *out = NULL, E_NOTIMPL;
}

typedef struct {
	IEnumUnknown face;
	LONG references;
	IUnknown **list;
	int count, at;
} held_list;

static held_list *list_of(IEnumUnknown *face) { return CONTAINING_RECORD(face, held_list, face); }

static HRESULT WINAPI list_QueryInterface(IEnumUnknown *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IEnumUnknown) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumUnknown_AddRef(face);
	return S_OK;
}

static ULONG WINAPI list_AddRef(IEnumUnknown *face) { return InterlockedIncrement(&list_of(face)->references); }

static ULONG WINAPI list_Release(IEnumUnknown *face)
{
	held_list *const self = list_of(face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		while (self->count) {
			--self->count;
			IUnknown_Release(self->list[self->count]);
		}
		release_memory(self->list);
		release_memory(self);
	}
	return left;
}

static HRESULT WINAPI list_Next(IEnumUnknown *face, ULONG count, IUnknown **out, ULONG *got)
{
	held_list *const self = list_of(face);
	ULONG index = 0;
	for (; index < count && self->at < self->count; ++index) {
		out[index] = self->list[self->at++];
		IUnknown_AddRef(out[index]);
	}
	if (got)
		*got = index;
	return index == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_Skip(IEnumUnknown *face, ULONG count)
{
	held_list *const self = list_of(face);
	const ULONG left = self->count - self->at;
	self->at += min(count, left);
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_Reset(IEnumUnknown *face)
{
	list_of(face)->at = 0;
	return S_OK;
}

static HRESULT WINAPI list_Clone(IEnumUnknown *face, IEnumUnknown **out) { return *out = NULL, E_NOTIMPL; }

static IEnumUnknownVtbl list_methods = {list_QueryInterface, list_AddRef, list_Release, list_Next, list_Skip, list_Reset, list_Clone};

static HRESULT WINAPI container_EnumObjects(IOleContainer *face, DWORD flags, IEnumUnknown **out)
{
	document *const page = of(face);
	held_list *const made = allocate(sizeof *made);
	node *one;
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &list_methods;
	made->references = 1;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (one->held) {
			IUnknown **const grown = resize(made->list, (made->count + 1) * sizeof *grown);
			if (!grown)
				break;
			made->list = grown;
			IUnknown_AddRef(one->held);
			grown[made->count++] = one->held;
		}
	*out = &made->face;
	return S_OK;
}

static HRESULT WINAPI container_LockContainer(IOleContainer *face, BOOL lock)
{
	if (lock)
		object_add(owner_of(face));
	else
		object_drop(owner_of(face));
	return S_OK;
}

static const IOleContainerVtbl container_methods = {COMMON(IOleContainer), container_ParseDisplayName, container_EnumObjects, container_LockContainer};
const face face_ole_container = {&IID_IOleContainer, &container_methods};

static HRESULT WINAPI site_SetSite(IObjectWithSite *face, IUnknown *site)
{
	IOleClientSite *client = NULL;
	IOleObject *own;
	HRESULT status = object_query(owner_of(face), &IID_IOleObject, (void **)&own);
	if (FAILED(status))
		return status;
	if (site)
		IUnknown_QueryInterface(site, &IID_IOleClientSite, (void **)&client);
	if (client || !site)
		status = IOleObject_SetClientSite(own, client);
	if (client)
		IOleClientSite_Release(client);
	IOleObject_Release(own);
	return status;
}

static HRESULT WINAPI site_GetSite(IObjectWithSite *face, REFIID riid, void **out)
{
	*out = NULL;
	return of(face)->site ? IOleClientSite_QueryInterface(of(face)->site, riid, out) : E_FAIL;
}

static const IObjectWithSiteVtbl site_methods = {COMMON(IObjectWithSite), site_SetSite, site_GetSite};
const face face_object_site = {&IID_IObjectWithSite, &site_methods};

static HRESULT WINAPI custom_SetUIHandler(ICustomDoc *face, IDocHostUIHandler *handler)
{
	document *const page = of(face);
	if (page->host_ui)
		IDocHostUIHandler_Release(page->host_ui);
	if ((page->host_ui = handler))
		IDocHostUIHandler_AddRef(handler);
	return S_OK;
}

static const ICustomDocVtbl custom_methods = {COMMON(ICustomDoc), custom_SetUIHandler};
const face face_custom_doc = {&IID_ICustomDoc, &custom_methods};
