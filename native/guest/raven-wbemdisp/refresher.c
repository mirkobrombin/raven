/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: objects and lists that are read anew together. */
#include "wbemdisp.h"

typedef struct refresher refresher;

typedef struct {
	thing base;
	refresher *owner;
	LONG index;
	BOOL set;
	IDispatch *held;
} refreshed;

struct refresher {
	thing base;
	refreshed **items;
	int count;
	LONG next;
	BOOL reconnect;
};

static HRESULT WINAPI refresher_Remove(refresher *self, LONG index, LONG flags);

/* ---- one of them ---- */

static HRESULT WINAPI refreshed_get_Index(refreshed *self, LONG *out) { return *out = self->index, S_OK; }

static HRESULT WINAPI refreshed_get_Refresher(refreshed *self, refresher **out)
{
	*out = self->owner;
	if (!self->owner)
		return tell(WBEM_E_NOT_FOUND);
	thing_AddRef(self->owner);
	return S_OK;
}

static HRESULT WINAPI refreshed_get_IsSet(refreshed *self, VARIANT_BOOL *out) { return *out = self->set ? VARIANT_TRUE : VARIANT_FALSE, S_OK; }

static HRESULT held(refreshed *self, BOOL set, IDispatch **out)
{
	*out = self->set == set ? self->held : NULL;
	if (*out)
		IDispatch_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI refreshed_get_Object(refreshed *self, IDispatch **out) { return held(self, FALSE, out); }
static HRESULT WINAPI refreshed_get_ObjectSet(refreshed *self, IDispatch **out) { return held(self, TRUE, out); }
static HRESULT WINAPI refreshed_Remove(refreshed *self, LONG flags) { return self->owner ? refresher_Remove(self->owner, self->index, flags) : tell(WBEM_E_NOT_FOUND); }

static const void *const refreshed_methods[] = {BASE, refreshed_get_Index, refreshed_get_Refresher, refreshed_get_IsSet, refreshed_get_Object, refreshed_get_ObjectSet,
	refreshed_Remove};
static const member refreshed_members[] = {{L"Index", 7, GET, "", 'l'}, {L"Refresher", 8, GET, "", 'u', 0, 1}, {L"IsSet", 9, GET, "", 'b', 0, 2},
	{L"Object", 10, GET, "", 'u', 0, 3}, {L"ObjectSet", 11, GET, "", 'u', 0, 4}, {L"Remove", 12, METHOD, "l", 0, 1, 5}};

static void refreshed_end(thing *face) { IDispatch_Release(((refreshed *)face)->held); }

static const thing_kind refreshed_kind = KIND(SWbemRefreshableItem, refreshed_members, refreshed_end, NULL, L"Index");

/* ---- all of them ---- */

static HRESULT WINAPI refresher_get_NewEnum(refresher *self, IUnknown **out)
{
	IDispatch **const items = allocate((self->count + 1) * sizeof *items);
	int index;
	if (!items)
		return E_OUTOFMEMORY;
	for (index = 0; index < self->count; ++index) {
		items[index] = (IDispatch *)self->items[index];
		thing_AddRef(items[index]);
	}
	return list_objects(items, self->count, out);
}

static int place_of(refresher *self, LONG index)
{
	int at;
	for (at = 0; at < self->count; ++at)
		if (self->items[at]->index == index)
			return at;
	return -1;
}

static HRESULT WINAPI refresher_Item(refresher *self, LONG index, refreshed **out)
{
	const int at = place_of(self, index);
	*out = at < 0 ? NULL : self->items[at];
	if (!*out)
		return tell(WBEM_E_NOT_FOUND);
	thing_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI refresher_get_Count(refresher *self, LONG *out) { return *out = self->count, S_OK; }
