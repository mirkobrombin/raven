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
