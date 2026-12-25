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
