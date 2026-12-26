/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The adapters of DXCore: how its objects are made and asked for, which properties they have and of what size, and what they refuse. What an adapter is differs between
 * machines, so that only what is true of all of them is told. */
#define COBJMACROS
#define INITGUID
#include "../../native/guest/raven-dxcore/dxcore_types.h"
#ifndef SHOW_LINES
#include "dxcore_answers.inc"
#endif
#include "measured_lines.h"

#define CALL(object, method, ...) (object)->calls->method(object, ##__VA_ARGS__)

static HRESULT (WINAPI *create)(REFIID iid, void **out);
static const GUID *const faces[] = {&IID_IUnknown, &factory_id, &factory1_id, &list_id, &adapter_id, &adapter1_id, &IID_IAgileObject};

static void show_faces(const char *what, void *object)
{
	IUnknown *const of = object, *face;
	note("%s is", what);
	for (int at = 0; at < ARRAYSIZE(faces); ++at) {
		const HRESULT status = IUnknown_QueryInterface(of, faces[at], (void **)&face);
		note(" %08lx", status);
		if (SUCCEEDED(status))
			IUnknown_Release(face);
	}
	note("\n");
}

static void show_adapter(factory_face *factory, adapter_face *adapter)
{
	static BYTE data[1024];
	LUID luid = {0};
	hardware_id id = {0};
	hardware_parts parts = {0};
	adapter_face *same = NULL;
	factory_face *from = NULL;
	budget_place place = {0};
	memory_budget budget = {0};
	SIZE_T size;
	HRESULT status, small, none, large;
	BYTE hardware = 3, integrated = 3, answer = 3;
	UINT64 kept = 0;
	show_faces("adapter", adapter);
	note("valid %d\n", CALL(adapter, is_valid));
	for (UINT32 property = 0; property < 20; ++property) {
		size = 77;
		status = CALL(adapter, property_size, property, &size);
		const int has = CALL(adapter, has_property, property);
		note("property %u: %d %08lx %d", property, has, status, property == PROPERTY_DESCRIPTION ? size > 1 : (int)size);
		if (FAILED(status)) {
			note("\n");
			continue;
		}
		none = CALL(adapter, get_property, property, size, NULL);
		small = CALL(adapter, get_property, property, size - 1, data);
		status = CALL(adapter, get_property, property, size, data);
		large = CALL(adapter, get_property, property, size + 1, data);
		note(" %08lx %08lx %08lx %08lx\n", none, small, status, large);
	}
	status = CALL(adapter, property_size, PROPERTY_LUID, NULL);
	note("no size %08lx\n", status);
	status = CALL(adapter, get_property, 0xdeadbeef, 0, data);
	note("no property %08lx\n", status);
	*data = 1;
	status = CALL(adapter, get_property, PROPERTY_DESCRIPTION, 2, data);
	note("cut name %08lx %d\n", status, *data);
	CALL(adapter, get_property, PROPERTY_HARDWARE_ID, sizeof id, &id);
	CALL(adapter, get_property, PROPERTY_HARDWARE_PARTS, sizeof parts, &parts);
	note("same %d %d %d\n", id.vendor == parts.vendor, id.device == parts.device, id.revision == parts.revision);
	CALL(adapter, get_property, PROPERTY_IS_HARDWARE, 1, &hardware);
	CALL(adapter, get_property, PROPERTY_IS_INTEGRATED, 1, &integrated);
	note("yes or no %d %d\n", hardware < 2, integrated < 2);
	for (UINT32 state = 0; state < 3; ++state) {
		const int has = CALL(adapter, has_state, state), can = CALL(adapter, can_set_state, state);
		note("state %u: %d %d\n", state, has, can);
	}
	status = CALL(adapter, get_state, STATE_IS_UPDATING, 0, NULL, 1, &answer);
	note("updating %08lx %d\n", status, answer);
	status = CALL(adapter, get_state, STATE_MEMORY_BUDGET, sizeof place, &place, sizeof budget, &budget);
	note("budget %08lx %d\n", status, budget.budget > 0);
	status = CALL(adapter, get_state, STATE_MEMORY_BUDGET, 0, NULL, sizeof budget, &budget);
	small = CALL(adapter, get_state, STATE_MEMORY_BUDGET, sizeof place, &place, sizeof budget - 1, &budget);
	none = CALL(adapter, get_state, STATE_MEMORY_BUDGET, sizeof place, &place, sizeof budget, NULL);
	note("budget %08lx %08lx %08lx\n", status, small, none);
	status = CALL(adapter, set_state, STATE_MEMORY_BUDGET, sizeof place, &place, sizeof kept, &kept);
	note("reserve %08lx\n", status);
	status = CALL(adapter, get_factory, &factory_id, (void **)&from);
	note("factory %08lx %d\n", status, from == factory);
	if (from)
		CALL(from, release);
	CALL(adapter, get_property, PROPERTY_LUID, sizeof luid, &luid);
	status = CALL(factory, by_luid, &luid, &adapter_id, (void **)&same);
	note("by luid %08lx %d\n", status, same == adapter);
	if (same)
		CALL(same, release);
	luid.LowPart ^= 0x5a5a5a5a;
	status = CALL(factory, by_luid, &luid, &adapter_id, (void **)&same);
	note("by another %08lx %d\n", status, !!same);
}

static void WINAPI hear(UINT32 type, IUnknown *object, void *context) {}

static void show_notices(factory_face *factory, list_face *list, adapter_face *adapter)
{
	UINT32 cookie, other;
	HRESULT status;
	for (UINT32 type = 0; type < 5; ++type) {
		const int has = CALL(factory, has_notice, type);
		note("notice %u: %d", type, has);
		cookie = 0;
		status = CALL(factory, want_notice, (IUnknown *)list, type, hear, NULL, &cookie);
		note(" of the list %08lx %d", status, !!cookie);
		if (SUCCEEDED(status))
			CALL(factory, unwant_notice, cookie);
		cookie = 0;
		status = CALL(factory, want_notice, (IUnknown *)adapter, type, hear, NULL, &cookie);
		note(" of the adapter %08lx %d\n", status, !!cookie);
		if (SUCCEEDED(status))
			CALL(factory, unwant_notice, cookie);
	}
	status = CALL(factory, want_notice, NULL, NOTICE_LIST_STALE, hear, NULL, &cookie);
	note("of nothing %08lx\n", status);
	status = CALL(factory, want_notice, (IUnknown *)list, NOTICE_LIST_STALE, NULL, NULL, &cookie);
	note("to nobody %08lx\n", status);
	status = CALL(factory, want_notice, (IUnknown *)list, NOTICE_LIST_STALE, hear, NULL, NULL);
	note("no cookie %08lx\n", status);
	CALL(factory, want_notice, (IUnknown *)list, NOTICE_LIST_STALE, hear, NULL, &cookie);
	CALL(factory, want_notice, (IUnknown *)list, NOTICE_LIST_STALE, hear, NULL, &other);
	note("two %d\n", cookie != other);
	status = CALL(factory, unwant_notice, cookie);
	const HRESULT again = CALL(factory, unwant_notice, cookie), last = CALL(factory, unwant_notice, other);
	note("unwant %08lx %08lx %08lx\n", status, again, last);
}

void raven_entry(void)
{
	static const UINT32 wrong[] = {7}, right[] = {PREFER_HARDWARE, PREFER_PERFORMANCE};
	factory_face *factory = NULL, *second = NULL;
	list_face *list = NULL, *other = NULL;
	adapter_face *adapter = NULL, *same = NULL;
	const GUID two[] = {has_d3d11, has_d3d12}, odd = {0x12345678};
	HRESULT status;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	create = (void *)GetProcAddress(LoadLibraryW(L"dxcore.dll"), "DXCoreCreateAdapterFactory");
	status = create(&factory_id, NULL);
	note("no place %08lx\n", status);
	status = create(&list_id, (void **)&factory);
	note("another %08lx %d\n", status, !!factory);
	status = create(&factory_id, (void **)&factory);
	note("factory %08lx\n", status);
	status = create(&factory_id, (void **)&second);
	note("again %08lx %d\n", status, factory == second);
	note("left %lu\n", CALL(second, release));
	show_faces("factory", factory);
	status = CALL(factory, list, 0, NULL, &list_id, (void **)&list);
	note("list of nothing %08lx\n", status);
	status = CALL(factory, list, 1, NULL, &list_id, (void **)&list);
	note("list of nothing %08lx\n", status);
	status = CALL(factory, list, 1, &has_d3d12, &factory_id, (void **)&list);
	note("list as another %08lx\n", status);
	status = CALL(factory, list, 1, &has_d3d12, &list_id, NULL);
	note("list nowhere %08lx\n", status);
	status = CALL(factory, list, 1, &odd, &list_id, (void **)&list);
	note("list of what nobody has %08lx %u\n", status, list ? CALL(list, count) : 77);
	if (list)
		CALL(list, release);
	list = NULL;
	status = CALL(factory, list, 2, two, &list_id, (void **)&list);
	note("list of two %08lx\n", status);
	if (list)
		CALL(list, release);
	list = NULL;
	status = CALL(factory, list, 1, &has_d3d12, &list_id, (void **)&list);
	CALL(factory, list, 1, &has_d3d12, &list_id, (void **)&other);
	note("list %08lx %d\n", status, list == other);
	note("left %lu\n", CALL(other, release));
	show_faces("list", list);
	const UINT32 count = CALL(list, count);
	const int stale = CALL(list, is_stale);
	note("adapters %d stale %d\n", count > 0, stale);
	if (!count) {
		measured_end();
		return;
	}
	for (UINT32 at = 0; at < 4; ++at) {
		const int can = CALL(list, can_prefer, at);
		note("prefer %u %d\n", at, can);
	}
	status = CALL(list, sort, 1, wrong);
	note("sort %08lx\n", status);
	status = CALL(list, sort, 0, right);
	note("sort %08lx\n", status);
	status = CALL(list, sort, 1, NULL);
	note("sort %08lx\n", status);
	status = CALL(list, sort, 2, right);
	note("sort %08lx\n", status);
	status = CALL(list, get, count, &adapter_id, (void **)&adapter);
	note("past the end %08lx %d\n", status, !!adapter);
	status = CALL(list, get, 0, &list_id, (void **)&adapter);
	note("as another %08lx\n", status);
	status = CALL(list, get, 0, &adapter_id, NULL);
	note("nowhere %08lx\n", status);
	status = CALL(list, get, 0, &adapter_id, (void **)&adapter);
	CALL(list, get, 0, &adapter_id, (void **)&same);
	note("adapter %08lx %d\n", status, adapter == same);
	CALL(same, release);
	status = CALL(list, get_factory, &factory_id, (void **)&second);
	note("its factory %08lx %d\n", status, factory == second);
	CALL(second, release);
	show_adapter(factory, adapter);
	show_notices(factory, list, adapter);
	const int d3d11 = CALL(adapter, has_attribute, &has_d3d11), d3d12 = CALL(adapter, has_attribute, &has_d3d12), nothing = CALL(adapter, has_attribute, &odd);
	note("attributes %d %d %d\n", d3d11, d3d12, nothing);
	CALL(adapter, release);
	note("left %lu\n", CALL(list, release));
	note("left %lu\n", CALL(factory, release));
	measured_end();
}
