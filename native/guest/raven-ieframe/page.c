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
