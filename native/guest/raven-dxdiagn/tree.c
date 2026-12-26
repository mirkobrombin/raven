/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven DirectX diagnostics: the containers, the provider that gives the first of them, and the class for COM. */
#include <initguid.h>
#include "dxdiagn.h"

static LONG objects;

/* ---- the tree ---- */

static IDxDiagContainerVtbl container_methods;

node *node_create(void)
{
	node *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (made) {
		made->iface.lpVtbl = &container_methods;
		made->root = made;
	}
	return made;
}

node *node_child(node *parent, const WCHAR *name)
{
	node *const made = parent ? node_create() : NULL;
	node **last = parent ? &parent->children : NULL;
	if (!made)
		return NULL;
	made->root = parent->root;
	lstrcpynW(made->name, name, ARRAYSIZE(made->name));
	while (*last)
		last = &(*last)->next;
	return *last = made;
}

node *node_numbered(node *parent)
{
	WCHAR name[12];
	int count = 0;
	const node *child;
	for (child = parent ? parent->children : NULL; child; child = child->next)
		++count;
	wsprintfW(name, L"%d", count);
	return node_child(parent, name);
}

void node_free(node *self)
{
	while (self->children) {
		node *const child = self->children;
		self->children = child->next;
		node_free(child);
	}
	while (self->properties) {
		property *const one = self->properties;
		self->properties = one->next;
		VariantClear(&one->value);
		HeapFree(GetProcessHeap(), 0, one);
	}
	HeapFree(GetProcessHeap(), 0, self);
}

static VARIANT *put(node *self, const WCHAR *name, VARTYPE type)
{
	property *const made = self ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made) : NULL;
	property **last = self ? &self->properties : NULL;
	if (!made)
		return NULL;
	made->name = name;
	made->value.vt = type;
	while (*last)
		last = &(*last)->next;
	*last = made;
	return &made->value;
}

void put_text(node *self, const WCHAR *name, const WCHAR *text)
{
	VARIANT *const value = put(self, name, VT_BSTR);
	if (value)
		value->bstrVal = SysAllocString(text);
}

void put_both(node *self, const WCHAR *localized, const WCHAR *english, const WCHAR *text)
{
	put_text(self, localized, text);
	put_text(self, english, text);
}

void put_number(node *self, const WCHAR *name, DWORD number)
{
	VARIANT *const value = put(self, name, VT_UI4);
	if (value)
		value->ulVal = number;
}

void put_flag(node *self, const WCHAR *name, BOOL flag)
{
	VARIANT *const value = put(self, name, VT_BOOL);
	if (value)
		value->boolVal = flag ? VARIANT_TRUE : VARIANT_FALSE;
}

/* Numbers of 64 bits are told as text, as automation of the time had no type for them. */
void put_large(node *self, const WCHAR *name, ULONGLONG number)
{
	WCHAR text[24], *at = text + ARRAYSIZE(text) - 1;
	*at = 0;
	do
		*--at = (WCHAR)('0' + number % 10);
	while (number /= 10);
	put_text(self, name, at);
}

/* ---- IDxDiagContainer ---- */

static node *from_container(IDxDiagContainer *iface) { return (node *)iface; }

static ULONG WINAPI container_add(IDxDiagContainer *iface)
{
	InterlockedIncrement(&from_container(iface)->root->holds);
	return (ULONG)InterlockedIncrement(&from_container(iface)->references);
}

static HRESULT WINAPI container_query(IDxDiagContainer *iface, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDxDiagContainer) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	container_add(iface);
	return S_OK;
}

static ULONG WINAPI container_release(IDxDiagContainer *iface)
{
	node *const root = from_container(iface)->root;
	const ULONG left = (ULONG)InterlockedDecrement(&from_container(iface)->references);
	if (!InterlockedDecrement(&root->holds))
		node_free(root);
	return left;
}

static HRESULT WINAPI container_children(IDxDiagContainer *iface, DWORD *out)
{
	const node *child;
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	for (child = from_container(iface)->children; child; child = child->next)
		++*out;
	return S_OK;
}

static HRESULT copy_name(const WCHAR *name, WCHAR *out, DWORD size)
{
	lstrcpynW(out, name, (int)size);
	return (DWORD)lstrlenW(name) < size ? S_OK : DXDIAG_E_INSUFFICIENT_BUFFER;
}

static HRESULT WINAPI container_child_name(IDxDiagContainer *iface, DWORD index, WCHAR *out, DWORD size)
{
	const node *child = from_container(iface)->children;
	if (!out || !size)
		return E_INVALIDARG;
	*out = 0;
	while (child && index--)
		child = child->next;
	return child ? copy_name(child->name, out, size) : E_INVALIDARG;
}

/* A path of names with dots between them leads through several containers at once. */
static HRESULT WINAPI container_child(IDxDiagContainer *iface, const WCHAR *path, IDxDiagContainer **out)
{
	node *at = from_container(iface);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!path)
		return E_INVALIDARG;
	do {
		int length = 0;
		node *child;
		while (path[length] && path[length] != '.')
			++length;
		for (child = at->children; child; child = child->next)
			if (lstrlenW(child->name) == length && CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, child->name, length, path, length) == CSTR_EQUAL)
				break;
		if (!child)
			return E_INVALIDARG;
		at = child;
		path += length;
	} while (*path++ == '.' && *path);
	*out = &at->iface;
	container_add(*out);
	return S_OK;
}

static HRESULT WINAPI container_count(IDxDiagContainer *iface, DWORD *out)
{
	const property *one;
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	for (one = from_container(iface)->properties; one; one = one->next)
		++*out;
	return S_OK;
}

static HRESULT WINAPI container_property_name(IDxDiagContainer *iface, DWORD index, WCHAR *out, DWORD size)
{
	const property *one = from_container(iface)->properties;
	if (!out || !size)
		return E_INVALIDARG;
	*out = 0;
	while (one && index--)
		one = one->next;
	return one ? copy_name(one->name, out, size) : E_INVALIDARG;
}

/* What the caller's variant held before is written over, not freed. */
static HRESULT WINAPI container_property(IDxDiagContainer *iface, const WCHAR *name, VARIANT *out)
{
	const property *one;
	if (!out || !name)
		return E_INVALIDARG;
	for (one = from_container(iface)->properties; one; one = one->next)
		if (!lstrcmpiW(one->name, name)) {
			VariantInit(out);
			return VariantCopy(out, (VARIANT *)&one->value);
		}
	return E_INVALIDARG;
}

static IDxDiagContainerVtbl container_methods = {container_query, container_add, container_release, container_children, container_child_name,
	container_child, container_count, container_property_name, container_property};

/* ---- IDxDiagProvider ---- */

typedef struct {
	IDxDiagProvider iface;
	LONG references;
	node *root;
} provider;

static HRESULT WINAPI provider_query(IDxDiagProvider *iface, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDxDiagProvider) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IDxDiagProvider_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI provider_add(IDxDiagProvider *iface) { return (ULONG)InterlockedIncrement(&((provider *)iface)->references); }

static ULONG WINAPI provider_release(IDxDiagProvider *iface)
{
	provider *const self = (provider *)iface;
	const ULONG left = (ULONG)InterlockedDecrement(&self->references);
	if (!left) {
		if (self->root)
			IDxDiagContainer_Release(&self->root->iface);
		HeapFree(GetProcessHeap(), 0, self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI provider_initialize(IDxDiagProvider *iface, DXDIAG_INIT_PARAMS *parameters)
{
	provider *const self = (provider *)iface;
	if (!parameters)
		return E_POINTER;
	if (parameters->dwSize != sizeof *parameters || parameters->dwDxDiagHeaderVersion != DXDIAG_DX9_SDK_VERSION)
		return E_INVALIDARG;
	if (self->root)
		return S_OK;
	if (!(self->root = node_create()))
		return E_OUTOFMEMORY;
	IDxDiagContainer_AddRef(&self->root->iface);
	gather(self->root);
	return S_OK;
}

static HRESULT WINAPI provider_root(IDxDiagProvider *iface, IDxDiagContainer **out)
{
	provider *const self = (provider *)iface;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!self->root)
		return CO_E_NOTINITIALIZED;
	*out = &self->root->iface;
	IDxDiagContainer_AddRef(*out);
	return S_OK;
}

static IDxDiagProviderVtbl provider_methods = {provider_query, provider_add, provider_release, provider_initialize, provider_root};

/* ---- the class ---- */

static HRESULT WINAPI class_query(IClassFactory *iface, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory) ? iface : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI class_add(IClassFactory *iface) { return 2; }
static ULONG WINAPI class_release(IClassFactory *iface) { return 1; }

static HRESULT WINAPI class_create(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
	provider *made;
	HRESULT result;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (!(made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made)))
		return E_OUTOFMEMORY;
	InterlockedIncrement(&objects);
	made->iface.lpVtbl = &provider_methods;
	made->references = 1;
	result = provider_query(&made->iface, riid, out);
	provider_release(&made->iface);
	return result;
}

static HRESULT WINAPI class_lock(IClassFactory *iface, BOOL lock) { return S_OK; }

static IClassFactoryVtbl class_methods = {class_query, class_add, class_release, class_create, class_lock};
static IClassFactory class_object = {&class_methods};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
	*out = NULL;
	return IsEqualGUID(clsid, &CLSID_DxDiagProvider) ? class_query(&class_object, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }
/* The class is registered with the system. */
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
