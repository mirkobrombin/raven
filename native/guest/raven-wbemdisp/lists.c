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

static HRESULT WINAPI set_ItemIndex(object_set *self, LONG index, IDispatch **out)
{
	const HRESULT status = index < 0 ? WBEM_E_NOT_FOUND : read_to(self, index);
	*out = SUCCEEDED(status) && index < self->count ? self->items[index] : NULL;
	if (!*out)
		return tell(FAILED(status) ? status : WBEM_E_NOT_FOUND);
	IDispatch_AddRef(*out);
	return S_OK;
}

IDispatch *set_at(IDispatch *set, int index)
{
	IDispatch *found;
	return SUCCEEDED(set_ItemIndex((object_set *)set, index, &found)) ? found : NULL;
}

static const void *const set_methods[] = {BASE, set_get_NewEnum, set_Item, set_get_Count, set_get_Security, set_ItemIndex};
static const member set_members[] = {{L"_NewEnum", 7, GET, "", 'u'}, {L"Item", 8, METHOD, "sl", 'u', 1, DISPID_VALUE}, {L"Count", 9, GET, "", 'l', 0, 1},
	{L"Security_", 10, GET, "", 'u', 0, 4}, {L"ItemIndex", 11, METHOD, "l", 'u', 0, 5}};

static void empty(object_set *self)
{
	while (self->count) {
		IDispatch *const last = self->items[--self->count];
		IDispatch_Release(last);
	}
	if (self->from)
		IEnumWbemClassObject_Release(self->from);
	self->from = NULL;
}

static void set_end(thing *face)
{
	object_set *const self = (object_set *)face;
	empty(self);
	release_memory(self->items);
	release_memory(self->text);
	if (self->security)
		IDispatch_Release(self->security);
	thing_Release(self->of);
}

static const thing_kind set_kind = KIND(SWbemObjectSet, set_members, set_end, NULL, NULL);

HRESULT set_new(IEnumWbemClassObject *from, services *of, void *out)
{
	object_set *const made = thing_new(sizeof *made, set_methods, &set_kind);
	*(void **)out = made;
	if (!made)
		return E_OUTOFMEMORY;
	made->of = of;
	thing_AddRef(of);
	made->from = from;
	IEnumWbemClassObject_AddRef(from);
	return S_OK;
}

static HRESULT ask(services *of, int source, const WCHAR *text, LONG flags, IEnumWbemClassObject **out)
{
	const BSTR words = SysAllocString(text ? text : L""), language = SysAllocString(L"WQL");
	const LONG kept = (flags & (WBEM_FLAG_USE_AMENDED_QUALIFIERS | WBEM_FLAG_FORWARD_ONLY)) | WBEM_FLAG_RETURN_IMMEDIATELY;
	HRESULT status;
	*out = NULL;
	if (source == FROM_QUERY)
		status = IWbemServices_ExecQuery(of->real, language, words, kept, NULL, out);
	else if (source == FROM_CLASS)
		status = IWbemServices_CreateInstanceEnum(of->real, words, kept | (flags & WBEM_FLAG_SHALLOW), NULL, out);
	else
		status = IWbemServices_CreateClassEnum(of->real, words, kept | (flags & WBEM_FLAG_SHALLOW), NULL, out);
	SysFreeString(words);
	SysFreeString(language);
	return status;
}

static HRESULT make(services *of, int source, const WCHAR *text, LONG flags, void *out)
{
	IEnumWbemClassObject *from;
	HRESULT status = ask(of, source, text, flags, &from);
	*(void **)out = NULL;
	if (FAILED(status))
		return tell(status);
	if (SUCCEEDED(status = set_new(from, of, out))) {
		object_set *const made = *(object_set **)out;
		made->source = source;
		made->flags = flags;
		made->text = copy_text(text);
	}
	IEnumWbemClassObject_Release(from);
	return status;
}

HRESULT set_query(services *of, const WCHAR *text, LONG flags, void *out) { return make(of, FROM_QUERY, text, flags, out); }
HRESULT set_instances(services *of, const WCHAR *name, LONG flags, void *out) { return make(of, FROM_CLASS, name, flags, out); }
HRESULT set_classes(services *of, const WCHAR *name, LONG flags, void *out) { return make(of, FROM_SUBCLASSES, name, flags, out); }

HRESULT set_refresh(IDispatch *set)
{
	object_set *const self = (object_set *)set;
	IEnumWbemClassObject *from;
	const HRESULT status = ask(self->of, self->source, self->text, self->flags, &from);
	if (FAILED(status))
		return status;
	empty(self);
	self->from = from;
	return S_OK;
}

/* ---- events ---- */

typedef struct {
	thing base;
	services *of;
	IDispatch *security;
	IEnumWbemClassObject *from;
} event_source;

static HRESULT WINAPI events_NextEvent(event_source *self, LONG timeout, void *out)
{
	IWbemClassObject *real = NULL;
	ULONG got = 0;
	HRESULT status = IEnumWbemClassObject_Next(self->from, timeout < 0 ? WBEM_INFINITE : timeout, 1, &real, &got);
	*(void **)out = NULL;
	if (FAILED(status) || !got)
		return tell(FAILED(status) ? status : (HRESULT)wbemErrTimedout);
	status = object_new(real, self->of, out);
	IWbemClassObject_Release(real);
	return status;
}

static HRESULT WINAPI events_get_Security(event_source *self, void *out) { return security_of(&self->security, out); }

static const void *const events_methods[] = {BASE, events_NextEvent, events_get_Security};
static const member events_members[] = {{L"NextEvent", 7, METHOD, "m", 'u', 1, 1}, {L"Security_", 8, GET, "", 'u', 0, 2}};

static void events_end(thing *face)
{
	event_source *const self = (event_source *)face;
	IEnumWbemClassObject_Release(self->from);
	if (self->security)
		IDispatch_Release(self->security);
	thing_Release(self->of);
}

static const thing_kind events_kind = KIND(SWbemEventSource, events_members, events_end, NULL, NULL);

HRESULT events_new(services *of, const WCHAR *text, LONG flags, void *out)
{
	const BSTR words = SysAllocString(text ? text : L""), language = SysAllocString(L"WQL");
	IEnumWbemClassObject *from = NULL;
	event_source *made;
	HRESULT status = IWbemServices_ExecNotificationQuery(of->real, language, words, WBEM_FLAG_RETURN_IMMEDIATELY | WBEM_FLAG_FORWARD_ONLY, NULL, &from);
	*(void **)out = NULL;
	SysFreeString(words);
	SysFreeString(language);
	if (FAILED(status))
		return tell(status);
	if (!(made = thing_new(sizeof *made, events_methods, &events_kind))) {
		IEnumWbemClassObject_Release(from);
		return E_OUTOFMEMORY;
	}
	made->from = from;
	made->of = of;
	thing_AddRef(of);
	*(void **)out = made;
	return S_OK;
}
