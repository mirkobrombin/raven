/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the objects of other libraries a page holds, each made from its class with the values the page gives it, and shown in
 * the element's place. */
#include "page.h"
#include <objsafe.h>
#include <ocidl.h>

/* ---- the values of the page, for the object ---- */

typedef struct {
	IPropertyBag face;
	LONG references;
	node *holder;
} values;

static values *of_bag(IPropertyBag *face) { return CONTAINING_RECORD(face, values, face); }

static HRESULT WINAPI bag_QueryInterface(IPropertyBag *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IPropertyBag) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IPropertyBag_AddRef(face);
	return S_OK;
}

static ULONG WINAPI bag_AddRef(IPropertyBag *face) { return InterlockedIncrement(&of_bag(face)->references); }

static ULONG WINAPI bag_Release(IPropertyBag *face)
{
	values *const self = of_bag(face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		object_drop(&self->holder->base);
		release_memory(self);
	}
	return left;
}

static const WCHAR *value_of(const node *holder, const WCHAR *name)
{
	const node *one;
	for (one = holder->first; one; one = node_after((node *)one, holder))
		if (is_tag(one, L"param") && attribute_of(one, L"name") && !lstrcmpiW(attribute_of(one, L"name"), name))
			return attribute_of(one, L"value") ? attribute_of(one, L"value") : L"";
	/* An embed says all in its own attributes. */
	return is_tag(holder, L"embed") ? attribute_of(holder, name) : NULL;
}

static HRESULT WINAPI bag_Read(IPropertyBag *face, LPCOLESTR name, VARIANT *out, IErrorLog *log)
{
	const WCHAR *const text = value_of(of_bag(face)->holder, name);
	const VARTYPE wanted = out->vt;
	if (!text)
		return E_INVALIDARG;
	give_text(out, text);
	return wanted == VT_EMPTY || wanted == VT_BSTR ? S_OK : VariantChangeType(out, out, 0, wanted);
}

static HRESULT WINAPI bag_Write(IPropertyBag *face, LPCOLESTR name, VARIANT *value) { return E_NOTIMPL; }

static IPropertyBagVtbl bag_methods = {bag_QueryInterface, bag_AddRef, bag_Release, bag_Read, bag_Write};

/* ---- the place the object is in ---- */

typedef struct {
	IOleClientSite client;
	IOleInPlaceSite place;
	IOleControlSite control;
	IServiceProvider services;
	IDispatch ambient;
	LONG references;
	/* NULL when the element is gone. */
	node *holder;
} site;

#define SITE(face, part) CONTAINING_RECORD(face, site, part)

static HRESULT query(site *self, REFIID riid, void **out)
{
	*out = NULL;
	if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IOleClientSite))
		*out = &self->client;
	else if (IsEqualGUID(riid, &IID_IOleInPlaceSite) || IsEqualGUID(riid, &IID_IOleWindow))
		*out = &self->place;
	else if (IsEqualGUID(riid, &IID_IOleControlSite))
		*out = &self->control;
	else if (IsEqualGUID(riid, &IID_IServiceProvider))
		*out = &self->services;
	else if (IsEqualGUID(riid, &IID_IDispatch))
		*out = &self->ambient;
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
UNKNOWN(IOleControlSite, control)
UNKNOWN(IServiceProvider, services)
UNKNOWN(IDispatch, ambient)

static HRESULT WINAPI client_SaveObject(IOleClientSite *face) { return S_OK; }

static HRESULT WINAPI client_GetMoniker(IOleClientSite *face, DWORD assign, DWORD which, IMoniker **out)
{
	const node *const holder = SITE(face, client)->holder;
	*out = NULL;
	return holder && holder->page->address ? CreateURLMonikerEx(NULL, holder->page->address, out, URL_MK_UNIFORM) : E_FAIL;
}

static HRESULT WINAPI client_GetContainer(IOleClientSite *face, IOleContainer **out)
{
	const node *const holder = SITE(face, client)->holder;
	*out = NULL;
	return holder ? object_query(&holder->page->base.base, &IID_IOleContainer, (void **)out) : E_FAIL;
}

static HRESULT WINAPI client_ShowObject(IOleClientSite *face) { return S_OK; }
static HRESULT WINAPI client_OnShowWindow(IOleClientSite *face, BOOL show) { return S_OK; }

static HRESULT WINAPI client_RequestNewObjectLayout(IOleClientSite *face)
{
	if (SITE(face, client)->holder)
		page_changed(SITE(face, client)->holder->page);
	return S_OK;
}

static IOleClientSiteVtbl client_methods = {client_QueryInterface, client_AddRef, client_Release, client_SaveObject, client_GetMoniker, client_GetContainer,
	client_ShowObject, client_OnShowWindow, client_RequestNewObjectLayout};

static HRESULT WINAPI place_GetWindow(IOleInPlaceSite *face, HWND *out)
{
	const node *const holder = SITE(face, place)->holder;
	*out = holder ? holder->page->window : NULL;
	return *out ? S_OK : E_FAIL;
}

static HRESULT WINAPI place_ContextSensitiveHelp(IOleInPlaceSite *face, BOOL enter) { return E_NOTIMPL; }
static HRESULT WINAPI place_CanInPlaceActivate(IOleInPlaceSite *face) { return SITE(face, place)->holder && SITE(face, place)->holder->page->window ? S_OK : S_FALSE; }
static HRESULT WINAPI place_OnInPlaceActivate(IOleInPlaceSite *face) { return S_OK; }
static HRESULT WINAPI place_OnUIActivate(IOleInPlaceSite *face) { return S_OK; }

static BOOL shown_box(node *holder, RECT *box)
{
	if (!element_box(holder, TRUE, box))
		return FALSE;
	OffsetRect(box, -holder->page->scroll_x, -holder->page->scroll_y);
	return TRUE;
}

static HRESULT WINAPI place_GetWindowContext(IOleInPlaceSite *face, IOleInPlaceFrame **frame, IOleInPlaceUIWindow **window, LPRECT box, LPRECT clip,
	LPOLEINPLACEFRAMEINFO info)
{
	node *const holder = SITE(face, place)->holder;
	*frame = NULL;
	*window = NULL;
	if (!holder || !holder->page->window)
		return E_FAIL;
	if ((*frame = holder->page->place_frame))
		IOleInPlaceFrame_AddRef(*frame);
	shown_box(holder, box);
	*clip = *box;
	info->fMDIApp = FALSE;
	info->hwndFrame = GetAncestor(holder->page->window, GA_ROOT);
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

static HRESULT WINAPI control_OnControlInfoChanged(IOleControlSite *face) { return S_OK; }
static HRESULT WINAPI control_LockInPlaceActive(IOleControlSite *face, BOOL lock) { return S_OK; }

static HRESULT WINAPI control_GetExtendedControl(IOleControlSite *face, IDispatch **out)
{
	node *const holder = SITE(face, control)->holder;
	*out = NULL;
	return holder ? object_query(&holder->base, &IID_IDispatch, (void **)out) : E_FAIL;
}

static HRESULT WINAPI control_TransformCoords(IOleControlSite *face, POINTL *himetric, POINTF *container, DWORD flags)
{
	const HDC dc = GetDC(NULL);
	const float across = (float)GetDeviceCaps(dc, LOGPIXELSX) / 2540, down = (float)GetDeviceCaps(dc, LOGPIXELSY) / 2540;
	ReleaseDC(NULL, dc);
	if (flags & XFORMCOORDS_HIMETRICTOCONTAINER) {
		container->x = himetric->x * across;
		container->y = himetric->y * down;
	} else {
		himetric->x = (LONG)(container->x / across);
		himetric->y = (LONG)(container->y / down);
	}
	return S_OK;
}

static HRESULT WINAPI control_TranslateAccelerator(IOleControlSite *face, MSG *message, DWORD keys) { return S_FALSE; }
static HRESULT WINAPI control_OnFocus(IOleControlSite *face, BOOL got) { return S_OK; }
static HRESULT WINAPI control_ShowPropertyFrame(IOleControlSite *face) { return E_NOTIMPL; }

static IOleControlSiteVtbl control_methods = {control_QueryInterface, control_AddRef, control_Release, control_OnControlInfoChanged, control_LockInPlaceActive,
	control_GetExtendedControl, control_TransformCoords, control_TranslateAccelerator, control_OnFocus, control_ShowPropertyFrame};

static HRESULT WINAPI services_QueryService(IServiceProvider *face, REFGUID service, REFIID riid, void **out)
{
	node *const holder = SITE(face, services)->holder;
	IServiceProvider *page;
	HRESULT status;
	*out = NULL;
	if (!holder || FAILED(status = object_query(&holder->page->base.base, &IID_IServiceProvider, (void **)&page)))
		return E_FAIL;
	status = IServiceProvider_QueryService(page, service, riid, out);
	IServiceProvider_Release(page);
	return status;
}

static IServiceProviderVtbl services_methods = {services_QueryInterface, services_AddRef, services_Release, services_QueryService};

/* What the surroundings of the object are like. */
static HRESULT WINAPI ambient_GetTypeInfoCount(IDispatch *face, UINT *count) { return *count = 0, S_OK; }
static HRESULT WINAPI ambient_GetTypeInfo(IDispatch *face, UINT index, LCID locale, ITypeInfo **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI ambient_GetIDsOfNames(IDispatch *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids) { return DISP_E_UNKNOWNNAME; }

static HRESULT WINAPI ambient_Invoke(IDispatch *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info,
	UINT *wrong)
{
	if (!out)
		return E_POINTER;
	switch (id) {
	case DISPID_AMBIENT_USERMODE: return give_flag(out, TRUE);
	case DISPID_AMBIENT_UIDEAD: case DISPID_AMBIENT_SHOWGRABHANDLES: case DISPID_AMBIENT_SHOWHATCHING: return give_flag(out, FALSE);
	case DISPID_AMBIENT_SUPPORTSMNEMONICS: case DISPID_AMBIENT_MESSAGEREFLECT: return give_flag(out, FALSE);
	case DISPID_AMBIENT_BACKCOLOR: return give_number(out, (LONG)(0x80000000 | COLOR_WINDOW));
	case DISPID_AMBIENT_FORECOLOR: return give_number(out, (LONG)(0x80000000 | COLOR_WINDOWTEXT));
	case DISPID_AMBIENT_LOCALEID: return give_number(out, GetUserDefaultLCID());
	}
	return DISP_E_MEMBERNOTFOUND;
}

static IDispatchVtbl ambient_methods = {ambient_QueryInterface, ambient_AddRef, ambient_Release, ambient_GetTypeInfoCount, ambient_GetTypeInfo,
	ambient_GetIDsOfNames, ambient_Invoke};

/* ---- making it ---- */

static BOOL class_of(node *holder, CLSID *out)
{
	static const WCHAR kinds[] = L"MIME\\Database\\Content Type\\";
	const WCHAR *const id = attribute_of(holder, L"classid"), *const type = attribute_of(holder, L"type");
	WCHAR text[64], key[200];
	DWORD size = sizeof text;
	if (id) {
		if (StrCmpNIW(id, L"clsid:", 6))
			return SUCCEEDED(CLSIDFromProgID(id, out));
		wnsprintfW(text, ARRAYSIZE(text), id[6] == '{' ? L"%s" : L"{%s}", id + 6);
		return SUCCEEDED(CLSIDFromString(text, out));
	}
	if (!type || lstrlenW(type) > 120)
		return FALSE;
	wsprintfW(key, L"%s%s", kinds, type);
	return !RegGetValueW(HKEY_CLASSES_ROOT, key, L"CLSID", RRF_RT_REG_SZ, NULL, text, &size) && SUCCEEDED(CLSIDFromString(text, out));
}

static BOOL give_values(node *holder, IUnknown *made)
{
	IPersistPropertyBag *bag;
	IPersistStreamInit *stream;
	HRESULT status = E_FAIL;
	if (SUCCEEDED(IUnknown_QueryInterface(made, &IID_IPersistPropertyBag, (void **)&bag))) {
		values *const own = allocate(sizeof *own);
		if (own) {
			own->face.lpVtbl = &bag_methods;
			own->references = 1;
			own->holder = holder;
			object_add(&holder->base);
			status = IPersistPropertyBag_Load(bag, &own->face, NULL);
			IPropertyBag_Release(&own->face);
		}
		IPersistPropertyBag_Release(bag);
	} else if (SUCCEEDED(IUnknown_QueryInterface(made, &IID_IPersistStreamInit, (void **)&stream))) {
		IDispatch *names;
		const node *one;
		status = IPersistStreamInit_InitNew(stream);
		IPersistStreamInit_Release(stream);
		/* An object without a way to be given values takes them as properties. */
		if (SUCCEEDED(IUnknown_QueryInterface(made, &IID_IDispatch, (void **)&names))) {
			for (one = holder->first; one; one = node_after((node *)one, holder)) {
				LPOLESTR name = (LPOLESTR)(is_tag(one, L"param") ? attribute_of(one, L"name") : NULL);
				DISPID id, put = DISPID_PROPERTYPUT;
				VARIANT value;
				DISPPARAMS params = {&value, &put, 1, 1};
				if (!name || FAILED(IDispatch_GetIDsOfNames(names, &IID_NULL, &name, 1, LOCALE_USER_DEFAULT, &id)))
					continue;
				give_text(&value, attribute_of(one, L"value") ? attribute_of(one, L"value") : L"");
				IDispatch_Invoke(names, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUT, &params, NULL, NULL, NULL);
				VariantClear(&value);
			}
			IDispatch_Release(names);
		}
	}
	return SUCCEEDED(status);
}

void start_object(node *holder)
{
	CLSID clsid;
	IUnknown *made = NULL;
	IOleObject *shown;
	IObjectWithSite *sited;
	site *own;
	SIZE size;
	if (!class_of(holder, &clsid) || !may_create(holder->page, &clsid))
		return;
	if (FAILED(CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER, &IID_IUnknown, (void **)&made)) || !made)
		return;
	if (!may_use(holder->page, &clsid, made) || !(own = allocate(sizeof *own))) {
		IUnknown_Release(made);
		return;
	}
	own->client.lpVtbl = &client_methods;
	own->place.lpVtbl = &place_methods;
	own->control.lpVtbl = &control_methods;
	own->services.lpVtbl = &services_methods;
	own->ambient.lpVtbl = &ambient_methods;
	own->references = 1;
	own->holder = holder;
	holder->held = made;
	holder->held_site = own;
	if (SUCCEEDED(IUnknown_QueryInterface(made, &IID_IOleObject, (void **)&shown))) {
		IOleObject_SetClientSite(shown, &own->client);
		give_values(holder, made);
		if (holder->page->window && !attribute_of(holder, L"hidden")) {
			RECT box;
			const WCHAR *const width = attribute_of(holder, L"width"), *const height = attribute_of(holder, L"height");
			size.cx = width ? StrToIntW(width) : 0;
			size.cy = height ? StrToIntW(height) : 0;
			if (size.cx && size.cy) {
				const HDC dc = GetDC(NULL);
				SIZEL extent = {MulDiv(size.cx, 2540, GetDeviceCaps(dc, LOGPIXELSX)), MulDiv(size.cy, 2540, GetDeviceCaps(dc, LOGPIXELSY))};
				ReleaseDC(NULL, dc);
				IOleObject_SetExtent(shown, DVASPECT_CONTENT, &extent);
			}
			page_changed(holder->page);
			if (shown_box(holder, &box) && !IsRectEmpty(&box))
				IOleObject_DoVerb(shown, OLEIVERB_INPLACEACTIVATE, NULL, &own->client, 0, holder->page->window, &box);
		}
		IOleObject_Release(shown);
	} else {
		if (SUCCEEDED(IUnknown_QueryInterface(made, &IID_IObjectWithSite, (void **)&sited))) {
			IObjectWithSite_SetSite(sited, (IUnknown *)&own->client);
			IObjectWithSite_Release(sited);
		}
		give_values(holder, made);
	}
}

void move_object(node *holder)
{
	IOleInPlaceObject *placed;
	RECT box;
	if (!holder->held || FAILED(IUnknown_QueryInterface(holder->held, &IID_IOleInPlaceObject, (void **)&placed)))
		return;
	if (shown_box(holder, &box))
		IOleInPlaceObject_SetObjectRects(placed, &box, &box);
	IOleInPlaceObject_Release(placed);
}

void stop_object(node *holder)
{
	IUnknown *const held = holder->held;
	site *const own = holder->held_site;
	IOleObject *shown;
	if (!held)
		return;
	holder->held = NULL;
	holder->held_site = NULL;
	if (own)
		own->holder = NULL;
	if (SUCCEEDED(IUnknown_QueryInterface(held, &IID_IOleObject, (void **)&shown))) {
		IOleObject_Close(shown, OLECLOSE_NOSAVE);
		IOleObject_SetClientSite(shown, NULL);
		IOleObject_Release(shown);
	}
	IUnknown_Release(held);
	if (own)
		drop(own);
}
