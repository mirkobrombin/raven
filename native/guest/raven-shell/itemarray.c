/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: arrays of shell items and their enumerators, and what a shell item binds to. */
#include "items.h"
#include <shlguid.h>

/* The items an array and its enumerators share. */
typedef struct {
	IShellItemArray face;
	LONG references;
	DWORD count;
	IShellItem *items[];
} item_array;

typedef struct {
	IEnumShellItems face;
	LONG references;
	item_array *array;
	DWORD next;
} item_enum;

static HRESULT WINAPI walk_query(IEnumShellItems *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IEnumShellItems) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumShellItems_AddRef(face);
	return S_OK;
}

static ULONG WINAPI walk_reference(IEnumShellItems *face) { return InterlockedIncrement(&((item_enum *)face)->references); }

static ULONG WINAPI walk_release(IEnumShellItems *face)
{
	item_enum *self = (item_enum *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		IShellItemArray_Release(&self->array->face);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static HRESULT WINAPI walk_next(IEnumShellItems *face, ULONG wanted, IShellItem **out, ULONG *fetched)
{
	item_enum *self = (item_enum *)face;
	ULONG given = 0;
	if (!out || (wanted > 1 && !fetched))
		return E_INVALIDARG;
	for (; given < wanted && self->next < self->array->count; ++given) {
		out[given] = self->array->items[self->next++];
		IShellItem_AddRef(out[given]);
	}
	if (fetched)
		*fetched = given;
	return given == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI walk_skip(IEnumShellItems *face, ULONG count)
{
	item_enum *self = (item_enum *)face;
	const DWORD left = self->array->count - self->next;
	self->next += count < left ? count : left;
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI walk_reset(IEnumShellItems *face)
{
	((item_enum *)face)->next = 0;
	return S_OK;
}

static HRESULT make_walk(item_array *array, DWORD next, IEnumShellItems **out);

static HRESULT WINAPI walk_clone(IEnumShellItems *face, IEnumShellItems **out)
{
	return make_walk(((item_enum *)face)->array, ((item_enum *)face)->next, out);
}

static const IEnumShellItemsVtbl walk_table = {walk_query, walk_reference, walk_release, walk_next, walk_skip, walk_reset, walk_clone};
