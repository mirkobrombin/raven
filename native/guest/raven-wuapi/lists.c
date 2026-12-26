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
