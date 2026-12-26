/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the objects of the text services share: finding interfaces, lists of things and the ones who listen. */
#include "msctf.h"

LONG objects;

HRESULT find_interface(void *object, const interface_place *places, UINT count, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	for (UINT index = 0; index < count; ++index)
		if (IsEqualIID(riid, places[index].iid)) {
			IUnknown *const found = (IUnknown *)((BYTE *)object + places[index].place);
			CALL(found, AddRef);
			*out = found;
			return S_OK;
		}
	return E_NOINTERFACE;
}

void *grow(void **all, ULONG *count, ULONG *room, SIZE_T size)
{
	if (*count == *room) {
		const ULONG wanted = *room ? *room * 2 : 8;
		void *const larger = *all ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, *all, wanted * size) : ALLOC(wanted * size);
		if (!larger)
			return NULL;
		*all = larger;
		*room = wanted;
	}
	return (BYTE *)*all + size * (*count)++;
}

HRESULT copy_value(VARIANT *to, const VARIANT *from) { return VariantCopy(to, (VARIANT *)from); }

/* ---- lists ---- */

typedef struct {
	const IID *iid;
	SIZE_T size;
	BOOL objects, usual_order;
} list_shape;

static const list_shape shapes[] = {
	[LIST_GUIDS] = {&IID_IEnumGUID, sizeof (GUID), FALSE, TRUE},
	[LIST_CONTEXTS] = {&IID_IEnumTfContexts, sizeof (void *), TRUE, FALSE},
	[LIST_DOCUMENTS] = {&IID_IEnumTfDocumentMgrs, sizeof (void *), TRUE, FALSE},
	[LIST_RANGES] = {&IID_IEnumTfRanges, sizeof (void *), TRUE, FALSE},
	[LIST_COMPOSITIONS] = {&IID_IEnumITfCompositionView, sizeof (void *), TRUE, FALSE},
	[LIST_PROPERTIES] = {&IID_IEnumTfProperties, sizeof (void *), TRUE, FALSE},
	[LIST_VALUES] = {&IID_IEnumTfPropertyValue, sizeof (TF_PROPERTYVAL), FALSE, FALSE},
	[LIST_PROFILES] = {&IID_IEnumTfInputProcessorProfiles, sizeof (TF_INPUTPROCESSORPROFILE), FALSE, FALSE},
	[LIST_LANGUAGES] = {&IID_IEnumTfLanguageProfiles, sizeof (TF_LANGUAGEPROFILE), FALSE, FALSE},
	[LIST_PROVIDERS] = {&IID_IEnumTfFunctionProviders, sizeof (void *), TRUE, FALSE},
	[LIST_ELEMENTS] = {&IID_IEnumTfUIElements, sizeof (void *), TRUE, FALSE},
	[LIST_ATTRIBUTES] = {&IID_IEnumTfDisplayAttributeInfo, sizeof (void *), TRUE, FALSE},
	[LIST_VIEWS] = {&IID_IEnumTfContextViews, sizeof (void *), TRUE, FALSE},
	[LIST_BAR_ITEMS] = {&IID_IEnumTfLangBarItems, sizeof (void *), TRUE, FALSE},
};

typedef struct {
	const void *lpVtbl;
	LONG references;
	list_kind kind;
	ULONG count, at;
	BYTE *items;
} list;

/* Copies items for someone who will own them. */
static void copy_items(list_kind kind, void *to, const void *from, ULONG count)
{
	const list_shape *const shape = &shapes[kind];
	CopyMemory(to, from, shape->size * count);
	for (ULONG index = 0; index < count; ++index)
		if (shape->objects)
			CALL(((IUnknown **)to)[index], AddRef);
		else if (kind == LIST_VALUES) {
			VARIANT *const value = &((TF_PROPERTYVAL *)to)[index].varValue;
			if (value->vt == VT_UNKNOWN && value->punkVal)
				CALL(value->punkVal, AddRef);
			else if (value->vt == VT_BSTR)
				value->bstrVal = SysAllocStringLen(value->bstrVal, SysStringLen(value->bstrVal));
		}
}

static HRESULT WINAPI list_query(list *self, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, shapes[self->kind].iid) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG WINAPI list_add(list *self) { return InterlockedIncrement(&self->references); }

static ULONG WINAPI list_release(list *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	for (ULONG index = 0; index < self->count; ++index)
		if (shapes[self->kind].objects)
			CALL(((IUnknown **)self->items)[index], Release);
		else if (self->kind == LIST_VALUES)
			VariantClear(&((TF_PROPERTYVAL *)self->items)[index].varValue);
	FREE(self->items);
	FREE(self);
	InterlockedDecrement(&objects);
	return 0;
}

static HRESULT WINAPI list_next(list *self, ULONG wanted, void *out, ULONG *fetched)
{
	const ULONG given = min(wanted, self->count - self->at);
	if (fetched)
		*fetched = 0;
	if (!out && wanted)
		return E_INVALIDARG;
	copy_items(self->kind, out, self->items + self->at * shapes[self->kind].size, given);
	self->at += given;
	if (fetched)
		*fetched = given;
	return given == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_skip(list *self, ULONG wanted)
{
	const ULONG passed = min(wanted, self->count - self->at);
	self->at += passed;
	return passed == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_reset(list *self)
{
	self->at = 0;
	return S_OK;
}

static HRESULT WINAPI list_clone(list *self, void **out)
{
	const HRESULT result = create_list(self->kind, self->items, self->count, out);
	if (SUCCEEDED(result))
		((list *)*out)->at = self->at;
	return result;
}

HRESULT create_list(list_kind kind, const void *items, ULONG count, void **out)
{
	static const void *const usual[] = {list_query, list_add, list_release, list_next, list_skip, list_reset, list_clone};
	static const void *const own[] = {list_query, list_add, list_release, list_clone, list_next, list_reset, list_skip};
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	list *const self = ALLOC(sizeof *self);
	BYTE *const copies = ALLOC(shapes[kind].size * count + 1);
	if (!self || !copies) {
		FREE(self);
		FREE(copies);
		return E_OUTOFMEMORY;
	}
	copy_items(kind, copies, items, count);
	*self = (list){shapes[kind].usual_order ? usual : own, 1, kind, count, 0, copies};
	InterlockedIncrement(&objects);
	*out = self;
	return S_OK;
}

/* ---- who listens ---- */

DWORD next_cookie(void)
{
	static LONG last;
	return InterlockedIncrement(&last);
}

HRESULT add_listener(listeners *self, const IID *const *known, UINT known_count, REFIID iid, IUnknown *sink, DWORD *cookie)
{
	IUnknown *found = NULL;
	UINT kind = 0;
	if (cookie)
		*cookie = MAXDWORD;
	if (!iid || !sink || !cookie)
		return E_INVALIDARG;
	while (kind < known_count && !IsEqualIID(iid, known[kind]))
		++kind;
	if (kind == known_count)
		return CONNECT_E_CANNOTCONNECT;
	if (FAILED(CALL(sink, QueryInterface, iid, (void **)&found)))
		return CONNECT_E_CANNOTCONNECT;
	listener *const added = grow((void **)&self->all, &self->count, &self->room, sizeof *added);
	if (!added) {
		CALL(found, Release);
		return E_OUTOFMEMORY;
	}
	*added = (listener){*iid, next_cookie(), found};
	*cookie = added->cookie;
	return S_OK;
}

HRESULT drop_listener(listeners *self, DWORD cookie)
{
	if (cookie == MAXDWORD)
		return E_INVALIDARG;
	for (ULONG index = 0; index < self->count; ++index)
		if (self->all[index].cookie == cookie) {
			IUnknown *const sink = self->all[index].sink;
			--self->count;
			MoveMemory(self->all + index, self->all + index + 1, (self->count - index) * sizeof *self->all);
			CALL(sink, Release);
			return S_OK;
		}
	return CONNECT_E_NOCONNECTION;
}

void drop_listeners(listeners *self)
{
	while (self->count)
		drop_listener(self, self->all[self->count - 1].cookie);
	FREE(self->all);
	*self = (listeners){0};
}

void *next_listener(const listeners *self, REFIID iid, DWORD *cookie)
{
	for (ULONG index = 0; index < self->count; ++index) {
		const listener *const one = &self->all[index];
		if (one->cookie > *cookie && IsEqualIID(&one->iid, iid)) {
			*cookie = one->cookie;
			CALL(one->sink, AddRef);
			return one->sink;
		}
	}
	return NULL;
}
