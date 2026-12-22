/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the system's monikers: what each is, how they compose, compare and are named. What they lead to is in
 * monikerbind.c. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"
#include "moniker.h"

static const GUID system_classes[] = {
	[KIND_COMPOSITE] = {0x00000309, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, [KIND_FILE] = {0x00000303, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
	[KIND_ANTI] = {0x00000305, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, [KIND_ITEM] = {0x00000304, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
	[KIND_POINTER] = {0x00000306, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, [KIND_CLASS] = {0x0000031a, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
};
static const GUID new_class = {0xecabafc6, 0x7f19, 0x11d2, {0x97, 0x8e, 0, 0, 0xf8, 0x75, 0x7e, 0x2a}};

moniker *raven_moniker_of(IMoniker *iface)
{
	return iface && iface->lpVtbl == &raven_moniker_table ? (moniker *)iface : NULL;
}

static WCHAR *copy_of(const WCHAR *text)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof(WCHAR);
	WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, size);
	if (copy)
		CopyMemory(copy, text, size);
	return copy;
}

HRESULT raven_new_moniker(moniker_kind kind, const WCHAR *delimiter, const WCHAR *text, REFCLSID clsid, IUnknown *object, IMoniker **out)
{
	moniker *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->iface.lpVtbl = (IMonikerVtbl *)&raven_moniker_table;
	self->refs = 1;
	self->kind = kind;
	self->delimiter = copy_of(delimiter ? delimiter : L"");
	self->text = copy_of(text ? text : L"");
	if (clsid)
		self->clsid = *clsid;
	self->object = object;
	if (object)
		IUnknown_AddRef(object);
	if (!self->delimiter || !self->text) {
		IMoniker_Release(&self->iface);
		return E_OUTOFMEMORY;
	}
	*out = &self->iface;
	return S_OK;
}

HRESULT raven_compose(IMoniker *const *parts, ULONG count, IMoniker **out)
{
	ULONG index;
	*out = count == 1 ? parts[0] : NULL;
	if (*out)
		IMoniker_AddRef(*out);
	if (count < 2)
		return S_OK;
	HRESULT result = raven_new_moniker(KIND_COMPOSITE, NULL, NULL, NULL, NULL, out);
	if (FAILED(result))
		return result;
	moniker *self = (moniker *)*out;
	self->parts = HeapAlloc(GetProcessHeap(), 0, count * sizeof *parts);
	if (!self->parts) {
		IMoniker_Release(*out);
		*out = NULL;
		return E_OUTOFMEMORY;
	}
	for (index = 0; index < count; ++index) {
		self->parts[index] = parts[index];
		IMoniker_AddRef(parts[index]);
	}
	self->count = count;
	return S_OK;
}

static HRESULT WINAPI moniker_QueryInterface(IMoniker *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IPersist) || IsEqualIID(iid, &IID_IPersistStream) || IsEqualIID(iid, &IID_IMoniker) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMoniker_AddRef(iface);
	return S_OK;
}
