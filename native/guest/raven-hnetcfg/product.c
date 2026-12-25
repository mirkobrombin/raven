/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hnetcfg component: the firewalls of other makers, which say what they take over for as long as they hold on to their registration. */
#include "hnetcfg.h"

typedef struct product product;
struct product {
	thing base;
	BSTR name, path;
	VARIANT categories;
	product *next;
};

static product *registered;
static CRITICAL_SECTION registered_lock = {(void *)-1, -1, 0, 0, 0, 0};

static void product_end(thing *base)
{
	product *const self = (product *)base;
	SysFreeString(self->name);
	SysFreeString(self->path);
	VariantClear(&self->categories);
}

static HRESULT WINAPI product_get_RuleCategories(INetFwProduct *face, VARIANT *out)
{
	VariantInit(out);
	return VariantCopy(out, &((product *)face)->categories);
}

static HRESULT WINAPI product_put_RuleCategories(INetFwProduct *face, VARIANT value)
{
	return value.vt == (VT_ARRAY | VT_VARIANT) ? VariantCopy(&((product *)face)->categories, &value) : E_INVALIDARG;
}

static HRESULT WINAPI product_get_DisplayName(INetFwProduct *face, BSTR *out) { return give_text(out, ((product *)face)->name); }

static HRESULT WINAPI product_put_DisplayName(INetFwProduct *face, BSTR text)
{
	product *const self = (product *)face;
	const BSTR made = text && *text ? SysAllocString(text) : NULL;
	if (!made)
		return text && *text ? E_OUTOFMEMORY : E_INVALIDARG;
	SysFreeString(self->name);
	self->name = made;
	return S_OK;
}

static HRESULT WINAPI product_get_PathToSignedProductExe(INetFwProduct *face, BSTR *out) { return give_text(out, ((product *)face)->path); }

static const INetFwProductVtbl product_methods = {BASE, product_get_RuleCategories, product_put_RuleCategories, product_get_DisplayName, product_put_DisplayName,
	product_get_PathToSignedProductExe};
static const thing_kind product_kind = {{&IID_INetFwProduct}, product_members, ARRAYSIZE(product_members), product_end};

HRESULT product_create(IDispatch **out)
{
	*out = thing_new(sizeof(product), &product_methods, &product_kind);
	return *out ? S_OK : E_OUTOFMEMORY;
}

/* ---- the registration ---- */

typedef struct {
	IUnknown face;
	LONG references;
	product *what;
} registration;

static HRESULT WINAPI registration_QueryInterface(IUnknown *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef(face);
	return S_OK;
}

static ULONG WINAPI registration_AddRef(IUnknown *face) { return InterlockedIncrement(&((registration *)face)->references); }
