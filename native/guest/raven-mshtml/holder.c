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
