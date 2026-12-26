/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* How input methods want their text shown: programs find it here by the identifier that stands along the text. */
#include "document.h"

static const GUID provider_category = {0x046b8c80, 0x1647, 0x40f7, {0x9b, 0x21, 0xb9, 0x3b, 0x81, 0xaa, 0xbc, 0x1b}};
static const GUID provider_interface = {0xfee47777, 0x163c, 0x4769, {0x99, 0x6a, 0x6e, 0x9c, 0x50, 0xad, 0x8f, 0x54}};

/* ITfDisplayAttributeProvider, which the headers lack. */
typedef struct provider provider;

typedef struct {
	HRESULT (WINAPI *QueryInterface)(provider *self, REFIID riid, void **out);
	ULONG (WINAPI *AddRef)(provider *self);
	ULONG (WINAPI *Release)(provider *self);
	HRESULT (WINAPI *EnumDisplayAttributeInfo)(provider *self, IEnumTfDisplayAttributeInfo **out);
	HRESULT (WINAPI *GetDisplayAttributeInfo)(provider *self, REFGUID name, ITfDisplayAttributeInfo **out);
} provider_methods;

struct provider {
	const provider_methods *lpVtbl;
};

static HRESULT list_providers(IEnumGUID **out)
{
	ITfCategoryMgr *categories;
	HRESULT result = create_categories(NULL, &IID_ITfCategoryMgr, (void **)&categories);
	if (FAILED(result))
		return result;
	result = CALL(categories, EnumItemsInCategory, &provider_category, out);
	CALL(categories, Release);
	return result;
}

static HRESULT open_provider(REFCLSID class, provider **out) { return CoCreateInstance(class, NULL, CLSCTX_INPROC_SERVER, &provider_interface, (void **)out); }

static HRESULT WINAPI attributes_query(ITfDisplayAttributeMgr *iface, REFIID riid, void **out)
{
	static const interface_place places[] = {{&IID_IUnknown, 0}, {&IID_ITfDisplayAttributeMgr, 0}};
	return find_interface(iface, places, COUNT(places), riid, out);
}

static ULONG WINAPI attributes_add(ITfDisplayAttributeMgr *iface) { return InterlockedIncrement(&objects) + 1; }
static ULONG WINAPI attributes_release(ITfDisplayAttributeMgr *iface) { return InterlockedDecrement(&objects); }
static HRESULT WINAPI attributes_update(ITfDisplayAttributeMgr *iface) { return S_OK; }

static HRESULT WINAPI attributes_list(ITfDisplayAttributeMgr *iface, IEnumTfDisplayAttributeInfo **out)
{
	ITfDisplayAttributeInfo *own[3], **all = NULL;
	ULONG count = 0, room = 0;
	IEnumGUID *classes;
	CLSID class;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	bridge_attributes(own);
	for (UINT index = 0; index < COUNT(own); ++index) {
		ITfDisplayAttributeInfo **const place = grow((void **)&all, &count, &room, sizeof *all);
		if (place)
			*place = own[index];
	}
	if (SUCCEEDED(list_providers(&classes))) {
		while (CALL(classes, Next, 1, &class, NULL) == S_OK) {
			provider *from;
			IEnumTfDisplayAttributeInfo *infos;
			ITfDisplayAttributeInfo *info;
			if (FAILED(open_provider(&class, &from)))
				continue;
			if (SUCCEEDED(CALL(from, EnumDisplayAttributeInfo, &infos))) {
				while (CALL(infos, Next, 1, &info, NULL) == S_OK) {
					ITfDisplayAttributeInfo **const place = grow((void **)&all, &count, &room, sizeof *all);
					if (place)
						*place = info;
					else
						CALL(info, Release);
				}
				CALL(infos, Release);
			}
			CALL(from, Release);
		}
		CALL(classes, Release);
	}
	const HRESULT result = create_list(LIST_ATTRIBUTES, all, count, (void **)out);
	for (ULONG index = 0; index < count; ++index)
		CALL(all[index], Release);
	FREE(all);
	return result;
}

static HRESULT WINAPI attributes_get(ITfDisplayAttributeMgr *iface, REFGUID name, ITfDisplayAttributeInfo **out, CLSID *owner)
{
	IEnumGUID *classes;
	CLSID class;
	if (!name || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (owner)
		*owner = (CLSID){0};
	if (SUCCEEDED(bridge_attribute(name, out)))
		return S_OK;
	if (FAILED(list_providers(&classes)))
		return E_INVALIDARG;
	while (!*out && CALL(classes, Next, 1, &class, NULL) == S_OK) {
		provider *from;
		if (FAILED(open_provider(&class, &from)))
			continue;
		if (FAILED(CALL(from, GetDisplayAttributeInfo, name, out)))
			*out = NULL;
		else if (owner)
			*owner = class;
		CALL(from, Release);
	}
	CALL(classes, Release);
	return *out ? S_OK : E_INVALIDARG;
}

HRESULT create_attributes(IUnknown *outer, REFIID riid, void **out)
{
	static ITfDisplayAttributeMgrVtbl methods = {attributes_query, attributes_add, attributes_release, attributes_update, attributes_list, attributes_get};
	static ITfDisplayAttributeMgr own = {&methods};
	return outer ? CLASS_E_NOAGGREGATION : attributes_query(&own, riid, out);
}
