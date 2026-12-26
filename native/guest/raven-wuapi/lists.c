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
