/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What a program sees of DXCore: the calls of its objects in their order, the numbers it asks with and the records it gets. The program that tests the library is built
 * with it as well. */
#ifndef RAVEN_DXCORE_TYPES_H
#define RAVEN_DXCORE_TYPES_H

#include <windows.h>
#include <objbase.h>

enum {
	PROPERTY_LUID, PROPERTY_DRIVER_VERSION, PROPERTY_DESCRIPTION, PROPERTY_HARDWARE_ID, PROPERTY_DRIVER_MODEL, PROPERTY_COMPUTE_PREEMPTION, PROPERTY_GRAPHICS_PREEMPTION, PROPERTY_ADAPTER_MEMORY,
	PROPERTY_SYSTEM_MEMORY, PROPERTY_SHARED_MEMORY, PROPERTY_ACG, PROPERTY_IS_HARDWARE, PROPERTY_IS_INTEGRATED, PROPERTY_IS_DETACHABLE, PROPERTY_HARDWARE_PARTS, PROPERTY_PHYSICAL_COUNT,
	PROPERTY_ENGINE_COUNT, PROPERTY_ENGINE_NAME, PROPERTIES
};
enum { STATE_IS_UPDATING, STATE_MEMORY_BUDGET, STATE_MEMORY_USAGE };
enum { NOTICE_LIST_STALE, NOTICE_NOT_VALID, NOTICE_BUDGET, NOTICE_PROTECTION, NOTICES };
enum { PREFER_HARDWARE, PREFER_LEAST_POWER, PREFER_PERFORMANCE, PREFERENCES };
enum { RUNTIME_D3D11 = 1, RUNTIME_D3D12 = 2 };
enum { KIND_GPU = 1 };

typedef struct hardware_id {
	UINT32 vendor, device, subsystem, revision;
} hardware_id;
typedef struct hardware_parts {
	UINT32 vendor, device, subsystem, subsystem_vendor, revision;
} hardware_parts;
typedef struct budget_place {
	UINT32 node, group;
} budget_place;
typedef struct memory_budget {
	UINT64 budget, usage, available, reserved;
} memory_budget;
typedef struct memory_usage {
	UINT64 committed, resident;
} memory_usage;
typedef struct engine_name_place {
	UINT32 adapter, engine, size;
	WCHAR *name;
} engine_name_place;

typedef void (WINAPI *notice_call)(UINT32 type, IUnknown *object, void *context);
/* These answer with a byte. */
typedef BYTE yes_or_no;

typedef struct adapter_face adapter_face;
typedef struct adapter_calls {
	HRESULT (WINAPI *query)(adapter_face *self, REFIID iid, void **out);
	ULONG (WINAPI *add)(adapter_face *self);
	ULONG (WINAPI *release)(adapter_face *self);
	yes_or_no (WINAPI *is_valid)(adapter_face *self);
	yes_or_no (WINAPI *has_attribute)(adapter_face *self, REFGUID attribute);
	yes_or_no (WINAPI *has_property)(adapter_face *self, UINT32 property);
	HRESULT (WINAPI *get_property)(adapter_face *self, UINT32 property, SIZE_T size, void *out);
	HRESULT (WINAPI *property_size)(adapter_face *self, UINT32 property, SIZE_T *out);
	yes_or_no (WINAPI *has_state)(adapter_face *self, UINT32 state);
	HRESULT (WINAPI *get_state)(adapter_face *self, UINT32 state, SIZE_T in_size, const void *in, SIZE_T out_size, void *out);
	yes_or_no (WINAPI *can_set_state)(adapter_face *self, UINT32 state);
	HRESULT (WINAPI *set_state)(adapter_face *self, UINT32 state, SIZE_T in_size, const void *in, SIZE_T data_size, const void *data);
	HRESULT (WINAPI *get_factory)(adapter_face *self, REFIID iid, void **out);
	HRESULT (WINAPI *get_property_of)(adapter_face *self, UINT32 property, SIZE_T in_size, const void *in, SIZE_T out_size, void *out);
} adapter_calls;
struct adapter_face { const adapter_calls *calls; };

typedef struct list_face list_face;
typedef struct list_calls {
	HRESULT (WINAPI *query)(list_face *self, REFIID iid, void **out);
	ULONG (WINAPI *add)(list_face *self);
	ULONG (WINAPI *release)(list_face *self);
	HRESULT (WINAPI *get)(list_face *self, UINT32 index, REFIID iid, void **out);
	UINT32 (WINAPI *count)(list_face *self);
	yes_or_no (WINAPI *is_stale)(list_face *self);
	HRESULT (WINAPI *get_factory)(list_face *self, REFIID iid, void **out);
	HRESULT (WINAPI *sort)(list_face *self, UINT32 count, const UINT32 *preferences);
	yes_or_no (WINAPI *can_prefer)(list_face *self, UINT32 preference);
} list_calls;
struct list_face { const list_calls *calls; };

typedef struct factory_face factory_face;
typedef struct factory_calls {
	HRESULT (WINAPI *query)(factory_face *self, REFIID iid, void **out);
	ULONG (WINAPI *add)(factory_face *self);
	ULONG (WINAPI *release)(factory_face *self);
	HRESULT (WINAPI *list)(factory_face *self, UINT32 count, const GUID *attributes, REFIID iid, void **out);
	HRESULT (WINAPI *by_luid)(factory_face *self, const LUID *luid, REFIID iid, void **out);
	yes_or_no (WINAPI *has_notice)(factory_face *self, UINT32 type);
	HRESULT (WINAPI *want_notice)(factory_face *self, IUnknown *object, UINT32 type, notice_call call, void *context, UINT32 *cookie);
	HRESULT (WINAPI *unwant_notice)(factory_face *self, UINT32 cookie);
	HRESULT (WINAPI *list_for)(factory_face *self, UINT32 work, UINT32 runtimes, UINT32 kinds, REFIID iid, void **out);
} factory_calls;
struct factory_face { const factory_calls *calls; };
