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
