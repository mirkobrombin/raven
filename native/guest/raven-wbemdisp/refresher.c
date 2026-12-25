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

/* Takes the object or list over. */
static HRESULT keep(refresher *self, IDispatch *what, BOOL set, refreshed **out)
{
	refreshed **const grown = allocate((self->count + 1) * sizeof *grown);
	refreshed *const made = grown ? thing_new(sizeof *made, refreshed_methods, &refreshed_kind) : NULL;
	*out = made;
	if (!made) {
		release_memory(grown);
		IDispatch_Release(what);
		return E_OUTOFMEMORY;
	}
	CopyMemory(grown, self->items, self->count * sizeof *grown);
	release_memory(self->items);
	self->items = grown;
	grown[self->count++] = made;
	made->owner = self;
	made->index = ++self->next;
	made->set = set;
	made->held = what;
	thing_AddRef(made);
	return S_OK;
}

static HRESULT WINAPI refresher_Add(refresher *self, IDispatch *from, BSTR path, LONG flags, IDispatch *values, refreshed **out)
{
	ISWbemServicesEx *of;
	ISWbemObject *object;
	HRESULT status;
	*out = NULL;
	if (!from || FAILED(IDispatch_QueryInterface(from, &IID_ISWbemServicesEx, (void **)&of)))
		return tell(WBEM_E_INVALID_PARAMETER);
	status = ISWbemServicesEx_Get(of, path, flags, values, &object);
	ISWbemServicesEx_Release(of);
	return SUCCEEDED(status) ? keep(self, (IDispatch *)object, FALSE, out) : status;
}

static HRESULT WINAPI refresher_AddEnum(refresher *self, IDispatch *from, BSTR name, LONG flags, IDispatch *values, refreshed **out)
{
	ISWbemServicesEx *of;
	ISWbemObjectSet *set;
	HRESULT status;
	*out = NULL;
	if (!from || FAILED(IDispatch_QueryInterface(from, &IID_ISWbemServicesEx, (void **)&of)))
		return tell(WBEM_E_INVALID_PARAMETER);
	status = ISWbemServicesEx_InstancesOf(of, name, 0, values, &set);
	ISWbemServicesEx_Release(of);
	return SUCCEEDED(status) ? keep(self, (IDispatch *)set, TRUE, out) : status;
}

static HRESULT WINAPI refresher_Remove(refresher *self, LONG index, LONG flags)
{
	const int at = place_of(self, index);
	refreshed *gone;
	if (at < 0)
		return tell(WBEM_E_NOT_FOUND);
	gone = self->items[at];
	--self->count;
	MoveMemory(self->items + at, self->items + at + 1, (self->count - at) * sizeof *self->items);
	gone->owner = NULL;
	thing_Release(gone);
	return S_OK;
}

static HRESULT WINAPI refresher_Refresh(refresher *self, LONG flags)
{
	HRESULT status = S_OK;
	int index;
	for (index = 0; index < self->count; ++index) {
		const HRESULT one = self->items[index]->set ? set_refresh(self->items[index]->held) : object_refresh(self->items[index]->held);
		if (FAILED(one))
			status = one;
	}
	return tell(status);
}

static HRESULT WINAPI refresher_get_AutoReconnect(refresher *self, VARIANT_BOOL *out) { return *out = self->reconnect ? VARIANT_TRUE : VARIANT_FALSE, S_OK; }
static HRESULT WINAPI refresher_put_AutoReconnect(refresher *self, VARIANT_BOOL on) { return self->reconnect = on != VARIANT_FALSE, S_OK; }

static HRESULT WINAPI refresher_DeleteAll(refresher *self)
{
	while (self->count)
		refresher_Remove(self, self->items[self->count - 1]->index, 0);
	return S_OK;
}

static const void *const refresher_methods[] = {BASE, refresher_get_NewEnum, refresher_Item, refresher_get_Count, refresher_Add, refresher_AddEnum, refresher_Remove,
	refresher_Refresh, refresher_get_AutoReconnect, refresher_put_AutoReconnect, refresher_DeleteAll};
static const member refresher_members[] = {{L"_NewEnum", 7, GET, "", 'u'}, {L"Item", 8, METHOD, "l", 'u'}, {L"Count", 9, GET, "", 'l', 0, 1},
	{L"Add", 10, METHOD, "uslu", 'u', 2, 2}, {L"AddEnum", 11, METHOD, "uslu", 'u', 2, 3}, {L"Remove", 12, METHOD, "ll", 0, 1, 4}, {L"Refresh", 13, METHOD, "l", 0, 1, 5},
	{L"AutoReconnect", 14, GET, "", 'b', 0, 6}, {L"AutoReconnect", 15, PUT, "b", 0, 0, 6}, {L"DeleteAll", 16, METHOD, "", 0, 0, 7}};

static void refresher_end(thing *face)
{
	refresher_DeleteAll((refresher *)face);
	release_memory(((refresher *)face)->items);
}

static const thing_kind refresher_kind = KIND(SWbemRefresher, refresher_members, refresher_end, NULL, NULL);

HRESULT refresher_create(IDispatch **out)
{
	refresher *const made = thing_new(sizeof *made, refresher_methods, &refresher_kind);
	*out = (IDispatch *)made;
	if (!made)
		return E_OUTOFMEMORY;
	made->reconnect = TRUE;
	return S_OK;
}
