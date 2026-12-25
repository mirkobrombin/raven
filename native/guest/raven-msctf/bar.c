/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The language bar: text services put their buttons here. The desktop has a place of its own for input methods, so no bar is shown. */
#include "document.h"

/* What the headers lack: the bar is not shown. */
#ifndef TF_SFT_HIDDEN
#define TF_SFT_HIDDEN 8
#endif

typedef struct {
	DWORD cookie;
	GUID item;
	ITfLangBarItemSink *sink;
} item_sink;

typedef struct {
	ITfLangBarItemMgr ITfLangBarItemMgr_iface;
	LONG references;
	ITfLangBarItem **items;
	ULONG count, room;
	item_sink *sinks;
	ULONG sink_count, sink_room;
} item_manager;

static void items_free(item_manager *self)
{
	for (ULONG index = 0; index < self->count; ++index)
		CALL(self->items[index], Release);
	for (ULONG index = 0; index < self->sink_count; ++index)
		CALL(self->sinks[index].sink, Release);
	FREE(self->items);
	FREE(self->sinks);
	FREE(self);
}

static const interface_place items_places[] = {{&IID_IUnknown, 0}, {&IID_ITfLangBarItemMgr, 0}};

UNKNOWN(item_manager, items, ITfLangBarItemMgr_iface, ITfLangBarItemMgr)

static ITfLangBarItem *find(const item_manager *self, REFGUID name)
{
	TF_LANGBARITEMINFO info;
	for (ULONG index = 0; index < self->count; ++index)
		if (SUCCEEDED(CALL(self->items[index], GetInfo, &info)) && IsEqualGUID(&info.guidItem, name))
			return self->items[index];
	return NULL;
}

static HRESULT WINAPI items_list(ITfLangBarItemMgr *iface, IEnumTfLangBarItems **out)
{
	const item_manager *const self = (item_manager *)iface;
	return create_list(LIST_BAR_ITEMS, self->items, self->count, (void **)out);
}

static HRESULT WINAPI items_get(ITfLangBarItemMgr *iface, REFGUID name, ITfLangBarItem **out)
{
	if (!name || !out)
		return E_INVALIDARG;
	*out = find((item_manager *)iface, name);
	if (!*out)
		return E_FAIL;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI items_put(ITfLangBarItemMgr *iface, ITfLangBarItem *item)
{
	item_manager *const self = (item_manager *)iface;
	if (!item)
		return E_INVALIDARG;
	ITfLangBarItem **const place = grow((void **)&self->items, &self->count, &self->room, sizeof *place);
	if (!place)
		return E_OUTOFMEMORY;
	*place = item;
	CALL(item, AddRef);
	return S_OK;
}

static HRESULT WINAPI items_remove(ITfLangBarItemMgr *iface, ITfLangBarItem *item)
{
	item_manager *const self = (item_manager *)iface;
	if (!item)
		return E_INVALIDARG;
	for (ULONG index = 0; index < self->count; ++index)
		if (self->items[index] == item) {
			--self->count;
			MoveMemory(self->items + index, self->items + index + 1, (self->count - index) * sizeof *self->items);
			CALL(item, Release);
			return S_OK;
		}
	return E_FAIL;
}

static HRESULT WINAPI items_listen(ITfLangBarItemMgr *iface, ITfLangBarItemSink *sink, DWORD *cookie, REFGUID name)
{
	item_manager *const self = (item_manager *)iface;
	if (!sink || !cookie || !name)
		return E_INVALIDARG;
	item_sink *const place = grow((void **)&self->sinks, &self->sink_count, &self->sink_room, sizeof *place);
	if (!place)
		return E_OUTOFMEMORY;
	*place = (item_sink){*cookie = next_cookie(), *name, sink};
	CALL(sink, AddRef);
	return S_OK;
}

static HRESULT WINAPI items_deafen(ITfLangBarItemMgr *iface, DWORD cookie)
{
	item_manager *const self = (item_manager *)iface;
	for (ULONG index = 0; index < self->sink_count; ++index)
		if (self->sinks[index].cookie == cookie) {
			ITfLangBarItemSink *const sink = self->sinks[index].sink;
			self->sinks[index] = self->sinks[--self->sink_count];
			CALL(sink, Release);
			return S_OK;
		}
	return CONNECT_E_NOCONNECTION;
}

static HRESULT WINAPI items_area(ITfLangBarItemMgr *iface, DWORD thread, REFGUID name, RECT *out)
{
	if (!name || !out)
		return E_INVALIDARG;
	*out = (RECT){0};
	return S_FALSE;
}

static HRESULT WINAPI items_status(ITfLangBarItemMgr *iface, ULONG count, const GUID *names, DWORD *out)
{
	if (count && (!names || !out))
		return E_INVALIDARG;
	for (ULONG index = 0; index < count; ++index) {
		ITfLangBarItem *const item = find((item_manager *)iface, &names[index]);
		out[index] = 0;
		if (item)
			CALL(item, GetStatus, &out[index]);
	}
	return S_OK;
}

static HRESULT WINAPI items_number(ITfLangBarItemMgr *iface, ULONG *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((item_manager *)iface)->count;
	return S_OK;
}

static HRESULT WINAPI items_get_all(ITfLangBarItemMgr *iface, ULONG count, ITfLangBarItem **out, TF_LANGBARITEMINFO *infos, DWORD *status, ULONG *fetched)
{
	const item_manager *const self = (item_manager *)iface;
	const ULONG given = min(count, self->count);
	if (!out || !fetched)
		return E_INVALIDARG;
	for (ULONG index = 0; index < given; ++index) {
		out[index] = self->items[index];
		CALL(out[index], AddRef);
		if (infos)
			CALL(out[index], GetInfo, &infos[index]);
		if (status)
			CALL(out[index], GetStatus, &status[index]);
	}
	*fetched = given;
	return given == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI items_listen_all(ITfLangBarItemMgr *iface, ULONG count, ITfLangBarItemSink **sinks, const GUID *names, DWORD *cookies)
{
	HRESULT result = count && (!sinks || !names || !cookies) ? E_INVALIDARG : S_OK;
	for (ULONG index = 0; index < count && SUCCEEDED(result); ++index)
		result = items_listen(iface, sinks[index], &cookies[index], &names[index]);
	return result;
}

static HRESULT WINAPI items_deafen_all(ITfLangBarItemMgr *iface, ULONG count, DWORD *cookies)
{
	HRESULT result = count && !cookies ? E_INVALIDARG : S_OK;
	for (ULONG index = 0; index < count && SUCCEEDED(result); ++index)
		result = items_deafen(iface, cookies[index]);
	return result;
}
