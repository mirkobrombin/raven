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
static const thing_kind product_kind = {{&IID_INetFwProduct}, product_members, ARRAYSIZE(product_members), product_end, .type = L"INetFwProduct"};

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

static ULONG WINAPI registration_Release(IUnknown *face)
{
	registration *const self = (registration *)face;
	const ULONG left = InterlockedDecrement(&self->references);
	product **at;
	if (!left) {
		EnterCriticalSection(&registered_lock);
		for (at = &registered; *at && *at != self->what; at = &(*at)->next)
			;
		if (*at)
			*at = self->what->next;
		LeaveCriticalSection(&registered_lock);
		thing_Release(self->what);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static IUnknownVtbl registration_methods = {registration_QueryInterface, registration_AddRef, registration_Release};

static HRESULT WINAPI products_Register(INetFwProducts *face, INetFwProduct *given, IUnknown **out)
{
	INetFwProduct *asked;
	registration *made;
	WCHAR path[MAX_PATH];
	product *own;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!given || FAILED(IUnknown_QueryInterface((IUnknown *)given, &IID_INetFwProduct, (void **)&asked)))
		return E_INVALIDARG;
	own = asked->lpVtbl == &product_methods ? (product *)asked : NULL;
	if (!own || !own->name || own->categories.vt == VT_EMPTY || own->path || !(made = allocate(sizeof *made))) {
		INetFwProduct_Release(asked);
		return E_INVALIDARG;
	}
	GetModuleFileNameW(NULL, path, MAX_PATH);
	own->path = SysAllocString(path);
	made->face.lpVtbl = &registration_methods;
	made->references = 1;
	made->what = own;
	InterlockedIncrement(&objects);
	EnterCriticalSection(&registered_lock);
	own->next = registered;
	registered = own;
	LeaveCriticalSection(&registered_lock);
	*out = &made->face;
	return S_OK;
}

static HRESULT WINAPI products_get_Count(INetFwProducts *face, LONG *out)
{
	const product *each;
	*out = 0;
	EnterCriticalSection(&registered_lock);
	for (each = registered; each; each = each->next)
		++*out;
	LeaveCriticalSection(&registered_lock);
	return S_OK;
}

static HRESULT WINAPI products_Item(INetFwProducts *face, LONG index, INetFwProduct **out)
{
	product *each;
	*out = NULL;
	EnterCriticalSection(&registered_lock);
	for (each = registered; each && index > 0; each = each->next)
		--index;
	if (each && !index) {
		*out = (INetFwProduct *)each;
		thing_AddRef(each);
	}
	LeaveCriticalSection(&registered_lock);
	return *out ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static HRESULT WINAPI products_get__NewEnum(INetFwProducts *face, IUnknown **out)
{
	IDispatch **items;
	const product *each;
	int count = 0;
	*out = NULL;
	EnterCriticalSection(&registered_lock);
	for (each = registered; each; each = each->next)
		++count;
	items = allocate((count + 1) * sizeof *items);
	for (count = 0, each = registered; items && each; each = each->next) {
		items[count] = (IDispatch *)each;
		thing_AddRef(items[count++]);
	}
	LeaveCriticalSection(&registered_lock);
	return items ? list_objects(items, count, out) : E_OUTOFMEMORY;
}

static const INetFwProductsVtbl products_methods = {BASE, products_get_Count, products_Register, products_Item, products_get__NewEnum};
static const thing_kind products_kind = {{&IID_INetFwProducts}, products_members, ARRAYSIZE(products_members), NULL, .type = L"INetFwProducts"};

HRESULT products_create(IDispatch **out)
{
	*out = thing_new(sizeof(thing), &products_methods, &products_kind);
	return *out ? S_OK : E_OUTOFMEMORY;
}
