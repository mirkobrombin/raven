/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the libraries of dual interfaces share: IUnknown and IDispatch over the tables of members, lists, and the objects of classes. */
#include "dual.h"
#include "type_name.h"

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
		return self->kind->more ? self->kind->more(self, riid, out) : E_NOINTERFACE;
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
HRESULT WINAPI thing_GetTypeInfo(void *face, UINT index, LCID locale, ITypeInfo **out) { return type_name_new(((thing *)face)->kind->type, index, out); }

/* The member meant when a script names none. */
static const WCHAR *default_name(const thing_kind *kind) { return kind->value ? kind->value : L"Item"; }

/* A name's number is its own or one more than its first place in the table; those of a list's walk and of the member meant without a name are fixed. */
static DISPID number_of(const thing_kind *kind, int at)
{
	const member *const one = &kind->members[at];
	return one->id ? one->id : !lstrcmpW(one->name, L"_NewEnum") ? DISPID_NEWENUM : !lstrcmpW(one->name, default_name(kind)) ? DISPID_VALUE : at + 1;
}

HRESULT WINAPI thing_GetIDsOfNames(void *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids)
{
	const thing_kind *const kind = ((thing *)face)->kind;
	UINT index;
	int at;
	for (index = 0; index < count; ++index)
		ids[index] = DISPID_UNKNOWN;
	for (at = 0; count && at < kind->count; ++at)
		if (!lstrcmpiW(names[0], kind->members[at].name)) {
			ids[0] = number_of(kind, at);
			return count == 1 ? S_OK : DISP_E_UNKNOWNNAME;
		}
	return DISP_E_UNKNOWNNAME;
}
