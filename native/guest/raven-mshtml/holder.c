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
