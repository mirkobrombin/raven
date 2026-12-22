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

static ULONG WINAPI moniker_AddRef(IMoniker *iface)
{
	return InterlockedIncrement(&((moniker *)iface)->refs);
}

static ULONG WINAPI moniker_Release(IMoniker *iface)
{
	moniker *self = (moniker *)iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (refs)
		return refs;
	while (self->count)
		IMoniker_Release(self->parts[--self->count]);
	if (self->object)
		IUnknown_Release(self->object);
	HeapFree(GetProcessHeap(), 0, self->parts);
	HeapFree(GetProcessHeap(), 0, self->delimiter);
	HeapFree(GetProcessHeap(), 0, self->text);
	HeapFree(GetProcessHeap(), 0, self);
	return 0;
}

static HRESULT WINAPI moniker_GetClassID(IMoniker *iface, CLSID *out)
{
	const moniker *self = (moniker *)iface;
	if (!out)
		return E_POINTER;
	*out = self->kind == KIND_NEW ? new_class : system_classes[self->kind];
	return S_OK;
}

static HRESULT WINAPI moniker_IsDirty(IMoniker *iface)
{
	return S_FALSE;
}

static HRESULT WINAPI moniker_Load(IMoniker *iface, IStream *stream)
{
	return stream ? raven_moniker_load((moniker *)iface, stream) : E_INVALIDARG;
}

static HRESULT WINAPI moniker_Save(IMoniker *iface, IStream *stream, BOOL clear)
{
	return stream ? raven_moniker_save((moniker *)iface, stream) : E_INVALIDARG;
}

/* What saving writes, with room to spare: each part with its class, and its texts in both widths. */
static HRESULT WINAPI moniker_GetSizeMax(IMoniker *iface, ULARGE_INTEGER *out)
{
	const moniker *self = (moniker *)iface;
	ULARGE_INTEGER part;
	ULONG index;
	if (!out)
		return E_POINTER;
	out->QuadPart = 64 + (ULONGLONG)(lstrlenW(self->delimiter) + lstrlenW(self->text) + 2) * 4;
	for (index = 0; index < self->count; ++index)
		if (SUCCEEDED(IMoniker_GetSizeMax(self->parts[index], &part)))
			out->QuadPart += sizeof(CLSID) + part.QuadPart;
	return S_OK;
}

static HRESULT WINAPI moniker_BindToObject(IMoniker *iface, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return context && iid ? raven_bind_object((moniker *)iface, context, left, iid, out) : E_INVALIDARG;
}

static HRESULT WINAPI moniker_BindToStorage(IMoniker *iface, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return context && iid ? raven_bind_storage((moniker *)iface, context, left, iid, out) : E_INVALIDARG;
}

static HRESULT WINAPI moniker_Reduce(IMoniker *iface, IBindCtx *context, DWORD how, IMoniker **left, IMoniker **out)
{
	if (!out)
		return E_POINTER;
	*out = iface;
	IMoniker_AddRef(iface);
	return MK_S_REDUCED_TO_SELF;
}

/* --- Composition. --- */

static BOOL is_absolute(const WCHAR *path)
{
	return path[0] == '\\' || path[0] == '/' || (path[0] && path[1] == ':');
}

/* A relative path after another: each "..\" it starts with takes a folder, or the file, off the end of the first. */
static HRESULT join_paths(const moniker *first, const moniker *second, IMoniker **out)
{
	const WCHAR *rest = second->text;
	if (is_absolute(rest))
		return MK_E_SYNTAX;
	int length = lstrlenW(first->text);
	WCHAR *joined = HeapAlloc(GetProcessHeap(), 0, (length + lstrlenW(rest) + 2) * sizeof(WCHAR));
	if (!joined)
		return E_OUTOFMEMORY;
	lstrcpyW(joined, first->text);
	while (length && rest[0] == '.' && rest[1] == '.' && (rest[2] == '\\' || !rest[2])) {
		rest += rest[2] ? 3 : 2;
		while (length && joined[--length] != '\\')
			;
		joined[length] = 0;
	}
	if (length && joined[length - 1] != '\\' && *rest)
		lstrcatW(joined, L"\\");
	lstrcatW(joined, rest);
	const HRESULT result = raven_new_moniker(KIND_FILE, NULL, joined, NULL, NULL, out);
	HeapFree(GetProcessHeap(), 0, joined);
	return result;
}

static HRESULT WINAPI moniker_ComposeWith(IMoniker *iface, IMoniker *right, BOOL only_if_not_generic, IMoniker **out)
{
	const moniker *self = (moniker *)iface, *given = raven_moniker_of(right);
	DWORD system = MKSYS_NONE;
	if (!right || !out)
		return E_POINTER;
	*out = NULL;
	if (self->kind != KIND_COMPOSITE && self->kind != KIND_ANTI && IMoniker_IsSystemMoniker(right, &system) == S_OK && system == MKSYS_ANTIMONIKER)
		return S_OK;
	if (self->kind == KIND_FILE && given && given->kind == KIND_FILE)
		return join_paths(self, given, out);
	return only_if_not_generic ? MK_E_NEEDGENERIC : CreateGenericComposite(iface, right, out);
}

/* The parts of a moniker, each with a reference; a foreign composite counts as one part. */
static ULONG add_parts(IMoniker **row, IMoniker *item)
{
	const moniker *known = raven_moniker_of(item);
	ULONG index;
	if (!known || known->kind != KIND_COMPOSITE) {
		row[0] = item;
		IMoniker_AddRef(item);
		return 1;
	}
	for (index = 0; index < known->count; ++index) {
		row[index] = known->parts[index];
		IMoniker_AddRef(row[index]);
	}
	return known->count;
}

static ULONG parts_of(IMoniker *item)
{
	const moniker *known = raven_moniker_of(item);
	return known && known->kind == KIND_COMPOSITE ? known->count : item ? 1 : 0;
}
