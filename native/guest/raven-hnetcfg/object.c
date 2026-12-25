/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hnetcfg component: what the objects share, IUnknown and IDispatch over the tables of members, and lists. */
#include "hnetcfg.h"

LONG objects;

void *allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void release_memory(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

HRESULT give_text(BSTR *out, const WCHAR *text)
{
	if (!out)
		return E_POINTER;
	*out = text ? SysAllocString(text) : NULL;
	return text && !*out ? E_OUTOFMEMORY : S_OK;
}

HRESULT WINAPI thing_QueryInterface(void *face, REFIID riid, void **out)
{
	thing *const self = face;
	int index;
	BOOL known = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDispatch);
	if (!out)
		return E_POINTER;
	for (index = 0; index < (int)ARRAYSIZE(self->kind->faces) && self->kind->faces[index]; ++index)
		known |= IsEqualGUID(riid, self->kind->faces[index]);
	*out = known ? self : NULL;
	if (!known)
		return E_NOINTERFACE;
	thing_AddRef(self);
	return S_OK;
}

ULONG WINAPI thing_AddRef(void *face) { return InterlockedIncrement(&((thing *)face)->references); }

ULONG WINAPI thing_Release(void *face)
{
	thing *const self = face;
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->kind->end)
			self->kind->end(self);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

HRESULT WINAPI thing_GetTypeInfoCount(void *face, UINT *count) { return *count = 0, S_OK; }
HRESULT WINAPI thing_GetTypeInfo(void *face, UINT index, LCID locale, ITypeInfo **out) { return *out = NULL, E_NOTIMPL; }

/* A name's number is one more than its first place in the table; that of a list's walk is fixed. */
HRESULT WINAPI thing_GetIDsOfNames(void *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids)
{
	const thing_kind *const kind = ((thing *)face)->kind;
	UINT index;
	int at;
	for (index = 0; index < count; ++index)
		ids[index] = DISPID_UNKNOWN;
	for (at = 0; count && at < kind->count; ++at)
		if (!lstrcmpiW(names[0], kind->members[at].name)) {
			ids[0] = !lstrcmpW(kind->members[at].name, L"_NewEnum") ? DISPID_NEWENUM : at + 1;
			return count == 1 ? S_OK : DISP_E_UNKNOWNNAME;
		}
	return DISP_E_UNKNOWNNAME;
}

static const member *find_member(const thing_kind *kind, DISPID id, WORD flags)
{
	const WCHAR *const name = id == DISPID_NEWENUM ? L"_NewEnum" : id == DISPID_VALUE ? L"Item" : id > 0 && id <= kind->count ? kind->members[id - 1].name : L"";
	int at;
	for (at = 0; at < kind->count; ++at)
		if (kind->members[at].kind & flags && !lstrcmpW(kind->members[at].name, name))
			return &kind->members[at];
	/* Scripts say a method and a property with arguments alike. */
	for (at = 0; !(flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) && at < kind->count; ++at)
		if (kind->members[at].kind != DISPATCH_PROPERTYPUT && !lstrcmpW(kind->members[at].name, name))
			return &kind->members[at];
	return NULL;
}
