/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: the objects a query finds as a list, and the events of one that waits for them. */
#include "wbemdisp.h"

/* What a list was made of, so that it can be made again. */
enum { FROM_QUERY, FROM_CLASS, FROM_SUBCLASSES };

typedef struct {
	thing base;
	services *of;
	IDispatch *security;
	IEnumWbemClassObject *from;
	IDispatch **items;
	int count, room, source;
	LONG flags;
	WCHAR *text;
} object_set;

/* Reads the objects up to a place, or all of them for a place below zero. */
static HRESULT read_to(object_set *self, int place)
{
	while (self->from && (place < 0 || self->count <= place)) {
		IWbemClassObject *real = NULL;
		ULONG got = 0;
		HRESULT status = IEnumWbemClassObject_Next(self->from, WBEM_INFINITE, 1, &real, &got);
		if (status != S_OK || !got) {
			IEnumWbemClassObject_Release(self->from);
			self->from = NULL;
			return FAILED(status) ? tell(status) : S_OK;
		}
		if (self->count == self->room) {
			const int room = self->room * 2 + 16;
			IDispatch **const grown = allocate(room * sizeof *grown);
			if (!grown) {
				IWbemClassObject_Release(real);
				return E_OUTOFMEMORY;
			}
			CopyMemory(grown, self->items, self->count * sizeof *grown);
			release_memory(self->items);
			self->items = grown;
			self->room = room;
		}
		status = object_new(real, self->of, &self->items[self->count]);
		IWbemClassObject_Release(real);
		if (FAILED(status))
			return status;
		++self->count;
	}
	return S_OK;
}

static HRESULT WINAPI set_get_NewEnum(object_set *self, IUnknown **out)
{
	const HRESULT status = read_to(self, -1);
	IDispatch **items;
	int index;
	*out = NULL;
	if (FAILED(status))
		return status;
	if (!(items = allocate((self->count + 1) * sizeof *items)))
		return E_OUTOFMEMORY;
	for (index = 0; index < self->count; ++index) {
		items[index] = self->items[index];
		IDispatch_AddRef(items[index]);
	}
	return list_objects(items, self->count, out);
}

static HRESULT WINAPI set_Item(object_set *self, BSTR path, LONG flags, IDispatch **out)
{
	HRESULT status = read_to(self, -1);
	int index;
	*out = NULL;
	for (index = 0; SUCCEEDED(status) && path && !*out && index < self->count; ++index) {
		IWbemClassObject *const real = object_behind((IUnknown *)self->items[index]);
		const BSTR whole = path_text(real, TRUE), own = path_text(real, FALSE);
		if ((whole && !lstrcmpiW(whole, path)) || (own && !lstrcmpiW(own, path))) {
			*out = self->items[index];
			IDispatch_AddRef(*out);
		}
		SysFreeString(whole);
		SysFreeString(own);
		IWbemClassObject_Release(real);
	}
	return FAILED(status) || *out ? status : tell(WBEM_E_NOT_FOUND);
}

static HRESULT WINAPI set_get_Count(object_set *self, LONG *out)
{
	const HRESULT status = read_to(self, -1);
	*out = self->count;
	return status;
}

static HRESULT WINAPI set_get_Security(object_set *self, void *out) { return security_of(&self->security, out); }
