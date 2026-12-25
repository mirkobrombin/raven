/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: collections, whose items are found by number or by name. */
#include "ado.h"

HRESULT collection_add(collection *self, object *item)
{
	if (self->count == self->room) {
		const int room = self->room * 2 + 8;
		object **const grown = allocate(room * sizeof *grown);
		if (!grown)
			return E_OUTOFMEMORY;
		CopyMemory(grown, self->items, self->count * sizeof *grown);
		release_memory(self->items);
		self->items = grown;
		self->room = room;
	}
	self->items[self->count++] = item;
	return S_OK;
}

/* An item with an owner is only cut off from it. */
static void let_go(object *item)
{
	if (item->owner)
		object_detach(item);
	else
		object_drop(item);
}

void collection_remove(collection *self, int index)
{
	object *const item = self->items[index];
	MoveMemory(self->items + index, self->items + index + 1, (self->count - index - 1) * sizeof *self->items);
	--self->count;
	let_go(item);
}

void collection_clear(collection *self)
{
	while (self->count)
		let_go(self->items[--self->count]);
	release_memory(self->items);
	self->items = NULL;
	self->room = 0;
}

int collection_find(const collection *self, const VARIANT *index)
{
	VARIANT number;
	int each;
	while (V_VT(index) == (VT_BYREF | VT_VARIANT))
		index = V_VARIANTREF(index);
	if (V_VT(index) == VT_DISPATCH) {
		/* A field or a variable of a script stands for its value. */
		VARIANT text;
		VariantInit(&text);
		each = SUCCEEDED(VariantChangeType(&text, (VARIANT *)index, 0, VT_BSTR)) ? collection_find(self, &text) : -1;
		VariantClear(&text);
		return each;
	}
	if (V_VT(index) == VT_BSTR || V_VT(index) == (VT_BYREF | VT_BSTR)) {
		const WCHAR *const name = V_VT(index) == VT_BSTR ? V_BSTR(index) : *V_BSTRREF(index);
		for (each = 0; name && each < self->count; ++each) {
			const WCHAR *const own = self->items[each]->is->called(self->items[each]);
			if (own && !lstrcmpiW(own, name))
				return each;
		}
		return -1;
	}
	VariantInit(&number);
	if (FAILED(VariantChangeType(&number, (VARIANT *)index, 0, VT_I4)))
		return -1;
	return V_I4(&number) >= 0 && V_I4(&number) < self->count ? V_I4(&number) : -1;
}

HRESULT collection_item(collection *self, const VARIANT *index, void **out)
{
	int place;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if ((place = collection_find(self, index)) < 0)
		return fail(adErrItemNotFound);
	object_add(self->items[place]);
	*out = self->items[place];
	return S_OK;
}

HRESULT WINAPI collection_get_Count(void *face, long *out)
{
	if (!out)
		return E_POINTER;
	*out = ((collection *)face)->count;
	return S_OK;
}
