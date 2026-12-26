/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: lists of updates and of texts that programs fill, and those that only tell what is in them. */
#include "wuapi.h"

struct list {
	thing base;
	VARTYPE holds;
	BOOL fixed;
	VARIANT *items;
	LONG count, room;
};

static void list_end(thing *base)
{
	list *const self = (list *)base;
	while (self->count)
		VariantClear(&self->items[--self->count]);
	release_memory(self->items);
}

/* A place for one more item at an index, whose value is empty. */
static VARIANT *list_open(list *self, LONG index)
{
	LONG at;
	if (self->count == self->room) {
		const LONG room = self->room ? self->room * 2 : 8;
		VARIANT *const items = allocate(room * sizeof *items);
		if (!items)
			return NULL;
		for (at = 0; at < self->count; ++at)
			items[at] = self->items[at];
		release_memory(self->items);
		self->items = items;
		self->room = room;
	}
	for (at = self->count++; at > index; --at)
		self->items[at] = self->items[at - 1];
	VariantInit(&self->items[index]);
	return &self->items[index];
}

static void list_close(list *self, LONG index)
{
	--self->count;
	for (; index < self->count; ++index)
		self->items[index] = self->items[index + 1];
}

/* A text or an object of a program as an item: a list of updates takes nothing but updates. */
static HRESULT item_set(const list *self, VARIANT *item, void *given)
{
	VARIANT made;
	HRESULT status;
	VariantInit(&made);
	if (self->holds == VT_BSTR) {
		status = copy_text(&made.bstrVal, given);
	} else {
		status = given ? IUnknown_QueryInterface((IUnknown *)given, &IID_IUpdate, (void **)&made.pdispVal) : E_POINTER;
	}
	if (FAILED(status))
		return status;
	made.vt = self->holds;
	VariantClear(item);
	*item = made;
	return S_OK;
}

HRESULT list_take(list *self, IDispatch *object)
{
	VARIANT *const item = list_open(self, self->count);
	if (!item) {
		IDispatch_Release(object);
		return E_OUTOFMEMORY;
	}
	item->vt = VT_DISPATCH;
	item->pdispVal = object;
	return S_OK;
}

static HRESULT WINAPI list_get_Item(list *self, LONG index, void **out)
{
	VARIANT copy;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (index < 0 || index >= self->count)
		return WU_E_INVALIDINDEX;
	/* A copy of a missing text would be an empty one. */
	if (self->holds == VT_BSTR)
		return copy_text((BSTR *)out, self->items[index].bstrVal);
	VariantInit(&copy);
	status = VariantCopy(&copy, &self->items[index]);
	if (SUCCEEDED(status))
		*out = copy.byref;
	return status;
}

static HRESULT WINAPI list_put_Item(list *self, LONG index, void *value)
{
	if (self->fixed)
		return WU_E_NOT_SUPPORTED;
	return index < 0 || index >= self->count ? WU_E_INVALIDINDEX : item_set(self, &self->items[index], value);
}

static HRESULT WINAPI list_get__NewEnum(list *self, IUnknown **out)
{
	VARIANT *items;
	HRESULT status = S_OK;
	LONG at;
	if (!out)
		return E_POINTER;
	*out = NULL;
	items = allocate((self->count + 1) * sizeof *items);
	if (!items)
		return E_OUTOFMEMORY;
	for (at = 0; SUCCEEDED(status) && at < self->count; ++at)
		status = VariantCopy(&items[at], &self->items[at]);
	if (SUCCEEDED(status))
		return list_values(items, self->count, out);
	while (at--)
		VariantClear(&items[at]);
	release_memory(items);
	return status;
}

static HRESULT WINAPI list_get_Count(list *self, LONG *out) { return out ? (*out = self->count, S_OK) : E_POINTER; }
static HRESULT WINAPI list_get_ReadOnly(list *self, VARIANT_BOOL *out) { return out ? (*out = self->fixed ? VARIANT_TRUE : VARIANT_FALSE, S_OK) : E_POINTER; }

static HRESULT WINAPI list_Insert(list *self, LONG index, void *value)
{
	VARIANT made, *item;
	HRESULT status;
	VariantInit(&made);
	status = item_set(self, &made, value);
	if (SUCCEEDED(status) && self->fixed)
		status = WU_E_NOT_SUPPORTED;
	else if (SUCCEEDED(status) && (index < 0 || index > self->count))
		status = WU_E_INVALIDINDEX;
	item = SUCCEEDED(status) ? list_open(self, index) : NULL;
	if (!item) {
		VariantClear(&made);
		return FAILED(status) ? status : E_OUTOFMEMORY;
	}
	*item = made;
	return S_OK;
}

static HRESULT WINAPI list_Add(list *self, void *value, LONG *out)
{
	HRESULT status;
	if (!out)
		return E_POINTER;
	status = list_Insert(self, self->count, value);
	if (SUCCEEDED(status))
		*out = self->count - 1;
	return status;
}

static HRESULT WINAPI list_Clear(list *self)
{
	if (self->fixed)
		return WU_E_NOT_SUPPORTED;
	while (self->count)
		VariantClear(&self->items[--self->count]);
	return S_OK;
}

static HRESULT WINAPI list_Copy(list *self, IDispatch **out)
{
	list *made;
	HRESULT status = S_OK;
	LONG at;
	if (!out)
		return E_POINTER;
	*out = NULL;
	made = list_new(self->holds == VT_BSTR ? LIST_STRINGS : LIST_UPDATES, FALSE, NULL);
	if (!made)
		return E_OUTOFMEMORY;
	for (at = 0; SUCCEEDED(status) && at < self->count; ++at) {
		VARIANT *const item = list_open(made, at);
		status = item ? VariantCopy(item, &self->items[at]) : E_OUTOFMEMORY;
	}
	if (FAILED(status)) {
		thing_Release(made);
		return status;
	}
	*out = (IDispatch *)made;
	return S_OK;
}

static HRESULT WINAPI list_RemoveAt(list *self, LONG index)
{
	if (self->fixed)
		return WU_E_NOT_SUPPORTED;
	if (index < 0 || index > self->count)
		return WU_E_INVALIDINDEX;
	/* The place after the last item is none, and removing it is no mistake. */
	if (index < self->count) {
		VariantClear(&self->items[index]);
		list_close(self, index);
	}
	return S_OK;
}

static const void *const list_methods[] = {BASE, (void *)list_get_Item, (void *)list_put_Item, (void *)list_get__NewEnum, (void *)list_get_Count,
	(void *)list_get_ReadOnly, (void *)list_Add, (void *)list_Clear, (void *)list_Copy, (void *)list_Insert, (void *)list_RemoveAt};
static const void *const fixed_methods[] = {BASE, (void *)list_get_Item, (void *)list_get__NewEnum, (void *)list_get_Count};

static const thing_kind updates_kind = {{&IID_IUpdateCollection}, updates_members, ARRAYSIZE(updates_members), list_end, .type = L"IUpdateCollection"};
static const thing_kind strings_kind = {{&IID_IStringCollection}, strings_members, ARRAYSIZE(strings_members), list_end, .type = L"IStringCollection"};
static const thing_kind fixed_kinds[] = {
	{{&IID_ICategoryCollection}, fixed_members, ARRAYSIZE(fixed_members), list_end, .type = L"ICategoryCollection"},
	{{&IID_IUpdateExceptionCollection}, fixed_members, ARRAYSIZE(fixed_members), list_end, .type = L"IUpdateExceptionCollection"},
	{{&IID_IUpdateHistoryEntryCollection}, fixed_members, ARRAYSIZE(fixed_members), list_end, .type = L"IUpdateHistoryEntryCollection"},
	{{&IID_IUpdateServiceCollection}, fixed_members, ARRAYSIZE(fixed_members), list_end, .type = L"IUpdateServiceCollection"}};

list *list_new(list_kind kind, BOOL fixed, const IID *iid)
{
	const thing_kind *is = kind == LIST_STRINGS ? &strings_kind : &updates_kind;
	list *made;
	int index;
	for (index = 0; kind == LIST_FIXED && index < (int)ARRAYSIZE(fixed_kinds); ++index)
		if (IsEqualGUID(fixed_kinds[index].faces[0], iid))
			is = &fixed_kinds[index];
	made = thing_new(sizeof *made, kind == LIST_FIXED ? fixed_methods : list_methods, is);
	if (made) {
		made->holds = kind == LIST_STRINGS ? VT_BSTR : VT_DISPATCH;
		made->fixed = fixed;
	}
	return made;
}

HRESULT list_count(IDispatch *object, LONG *out)
{
	IUpdateCollection *updates;
	HRESULT status = IDispatch_QueryInterface(object, &IID_IUpdateCollection, (void **)&updates);
	if (FAILED(status))
		return status;
	status = IUpdateCollection_get_Count(updates, out);
	IUpdateCollection_Release(updates);
	return status;
}

HRESULT updates_create(IDispatch **out) { return give_new(list_new(LIST_UPDATES, FALSE, NULL), out); }
HRESULT strings_create(IDispatch **out) { return give_new(list_new(LIST_STRINGS, FALSE, NULL), out); }
