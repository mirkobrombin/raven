/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: the browser of a help window, with the site it lives in and the events it tells. */
#include "hhctrl.h"

typedef struct {
	IOleClientSite client;
	IOleInPlaceSite place;
	IServiceProvider services;
	IDispatch events;
	LONG references;
	help_window *owner;
	HWND parent;
	IConnectionPoint *point;
	DWORD cookie;
} site;

#define SITE(face, part) CONTAINING_RECORD(face, site, part)

static HRESULT query(site *self, REFIID riid, void **out)
{
	*out = NULL;
	if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IOleClientSite))
		*out = &self->client;
	else if (IsEqualGUID(riid, &IID_IOleInPlaceSite) || IsEqualGUID(riid, &IID_IOleWindow))
		*out = &self->place;
	else if (IsEqualGUID(riid, &IID_IServiceProvider))
		*out = &self->services;
	else if (IsEqualGUID(riid, &IID_IDispatch) || IsEqualGUID(riid, &DIID_DWebBrowserEvents2))
		*out = &self->events;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG drop(site *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left)
		release_memory(self);
	return left;
}

#define UNKNOWN(type, part) \
	static HRESULT WINAPI part##_QueryInterface(type *face, REFIID riid, void **out) { return query(SITE(face, part), riid, out); } \
	static ULONG WINAPI part##_AddRef(type *face) { return InterlockedIncrement(&SITE(face, part)->references); } \
	static ULONG WINAPI part##_Release(type *face) { return drop(SITE(face, part)); }

UNKNOWN(IOleClientSite, client)
UNKNOWN(IOleInPlaceSite, place)
UNKNOWN(IServiceProvider, services)
UNKNOWN(IDispatch, events)

static HRESULT WINAPI client_SaveObject(IOleClientSite *face) { return S_OK; }
static HRESULT WINAPI client_GetMoniker(IOleClientSite *face, DWORD assign, DWORD which, IMoniker **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI client_GetContainer(IOleClientSite *face, IOleContainer **out) { return *out = NULL, E_NOINTERFACE; }
static HRESULT WINAPI client_ShowObject(IOleClientSite *face) { return S_OK; }
static HRESULT WINAPI client_OnShowWindow(IOleClientSite *face, BOOL show) { return S_OK; }
static HRESULT WINAPI client_RequestNewObjectLayout(IOleClientSite *face) { return E_NOTIMPL; }

static IOleClientSiteVtbl client_methods = {client_QueryInterface, client_AddRef, client_Release, client_SaveObject, client_GetMoniker, client_GetContainer,
	client_ShowObject, client_OnShowWindow, client_RequestNewObjectLayout};

static HRESULT WINAPI place_GetWindow(IOleInPlaceSite *face, HWND *out) { return *out = SITE(face, place)->parent, S_OK; }
static HRESULT WINAPI place_ContextSensitiveHelp(IOleInPlaceSite *face, BOOL enter) { return E_NOTIMPL; }
static HRESULT WINAPI place_CanInPlaceActivate(IOleInPlaceSite *face) { return S_OK; }
static HRESULT WINAPI place_OnInPlaceActivate(IOleInPlaceSite *face) { return S_OK; }
static HRESULT WINAPI place_OnUIActivate(IOleInPlaceSite *face) { return S_OK; }

static HRESULT WINAPI place_GetWindowContext(IOleInPlaceSite *face, IOleInPlaceFrame **frame, IOleInPlaceUIWindow **window, LPRECT box, LPRECT clip,
	LPOLEINPLACEFRAMEINFO info)
{
	*frame = NULL;
	*window = NULL;
	GetClientRect(SITE(face, place)->parent, box);
	*clip = *box;
	info->fMDIApp = FALSE;
	info->hwndFrame = GetAncestor(SITE(face, place)->parent, GA_ROOT);
	info->haccel = NULL;
	info->cAccelEntries = 0;
	return S_OK;
}

static HRESULT WINAPI place_Scroll(IOleInPlaceSite *face, SIZE by) { return E_NOTIMPL; }
static HRESULT WINAPI place_OnUIDeactivate(IOleInPlaceSite *face, BOOL undoable) { return S_OK; }
static HRESULT WINAPI place_OnInPlaceDeactivate(IOleInPlaceSite *face) { return S_OK; }
static HRESULT WINAPI place_DiscardUndoState(IOleInPlaceSite *face) { return E_NOTIMPL; }
static HRESULT WINAPI place_DeactivateAndUndo(IOleInPlaceSite *face) { return E_NOTIMPL; }
static HRESULT WINAPI place_OnPosRectChange(IOleInPlaceSite *face, LPCRECT box) { return S_OK; }

static IOleInPlaceSiteVtbl place_methods = {place_QueryInterface, place_AddRef, place_Release, place_GetWindow, place_ContextSensitiveHelp,
	place_CanInPlaceActivate, place_OnInPlaceActivate, place_OnUIActivate, place_GetWindowContext, place_Scroll, place_OnUIDeactivate,
	place_OnInPlaceDeactivate, place_DiscardUndoState, place_DeactivateAndUndo, place_OnPosRectChange};

static HRESULT WINAPI services_QueryService(IServiceProvider *face, REFGUID service, REFIID riid, void **out) { return *out = NULL, E_NOINTERFACE; }

static IServiceProviderVtbl services_methods = {services_QueryInterface, services_AddRef, services_Release, services_QueryService};

static HRESULT WINAPI events_GetTypeInfoCount(IDispatch *face, UINT *count) { return *count = 0, S_OK; }
static HRESULT WINAPI events_GetTypeInfo(IDispatch *face, UINT index, LCID locale, ITypeInfo **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI events_GetIDsOfNames(IDispatch *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids) { return DISP_E_UNKNOWNNAME; }

static HRESULT WINAPI events_Invoke(IDispatch *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info,
	UINT *wrong)
{
	site *const self = SITE(face, events);
	if (id == DISPID_NAVIGATECOMPLETE2 && params->cArgs == 2 && self->owner && self->owner->browser) {
		BSTR address = NULL;
		if (SUCCEEDED(IWebBrowser2_get_LocationURL(self->owner->browser, &address)) && address)
			went_to(self->owner, address);
		SysFreeString(address);
	}
	return S_OK;
}

static IDispatchVtbl events_methods = {events_QueryInterface, events_AddRef, events_Release, events_GetTypeInfoCount, events_GetTypeInfo, events_GetIDsOfNames,
	events_Invoke};

IWebBrowser2 *create_browser(help_window *owner, HWND parent)
{
	site *const self = allocate(sizeof *self);
	IWebBrowser2 *browser = NULL;
	IConnectionPointContainer *points;
	IOleObject *object;
	RECT box;
	if (!self)
		return NULL;
	self->client.lpVtbl = &client_methods;
	self->place.lpVtbl = &place_methods;
	self->services.lpVtbl = &services_methods;
	self->events.lpVtbl = &events_methods;
	self->references = 1;
	self->owner = owner;
	self->parent = parent;
	if (SUCCEEDED(CoCreateInstance(&CLSID_WebBrowser, NULL, CLSCTX_INPROC_SERVER, &IID_IWebBrowser2, (void **)&browser))) {
		if (SUCCEEDED(IWebBrowser2_QueryInterface(browser, &IID_IOleObject, (void **)&object))) {
			GetClientRect(parent, &box);
			IOleObject_SetClientSite(object, &self->client);
			IOleObject_DoVerb(object, OLEIVERB_INPLACEACTIVATE, NULL, &self->client, 0, parent, &box);
			IOleObject_Release(object);
		}
		if (SUCCEEDED(IWebBrowser2_QueryInterface(browser, &IID_IConnectionPointContainer, (void **)&points))) {
			if (SUCCEEDED(IConnectionPointContainer_FindConnectionPoint(points, &DIID_DWebBrowserEvents2, &self->point)))
				IConnectionPoint_Advise(self->point, (IUnknown *)&self->events, &self->cookie);
			IConnectionPointContainer_Release(points);
		}
	} else {
		browser = NULL;
	}
	drop(self);
	return browser;
}

void move_browser(IWebBrowser2 *browser, const RECT *box)
{
	IOleInPlaceObject *object;
	if (SUCCEEDED(IWebBrowser2_QueryInterface(browser, &IID_IOleInPlaceObject, (void **)&object))) {
		IOleInPlaceObject_SetObjectRects(object, box, box);
		IOleInPlaceObject_Release(object);
	}
}

void close_browser(IWebBrowser2 *browser)
{
	IOleClientSite *client = NULL;
	IOleObject *object;
	if (FAILED(IWebBrowser2_QueryInterface(browser, &IID_IOleObject, (void **)&object)))
		return;
	if (SUCCEEDED(IOleObject_GetClientSite(object, &client)) && client) {
		site *const self = SITE(client, client);
		self->owner = NULL;
		if (self->point) {
			IConnectionPoint *const point = self->point;
			self->point = NULL;
			IConnectionPoint_Unadvise(point, self->cookie);
			IConnectionPoint_Release(point);
		}
		IOleClientSite_Release(client);
	}
	IOleObject_Close(object, OLECLOSE_NOSAVE);
	IOleObject_SetClientSite(object, NULL);
	IOleObject_Release(object);
	IWebBrowser2_Release(browser);
}
