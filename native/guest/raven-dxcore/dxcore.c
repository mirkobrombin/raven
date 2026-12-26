/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* DXCore: the graphics adapters without what draws on them. It has what DXGI knows of each, and asks Direct3D whether it can use one. The adapters are looked for when the
 * one factory of a process is made, and last as long as somebody has it. */
#define INITGUID
#define COBJMACROS
#include "dxcore_types.h"
#include <dxgi1_6.h>

#define MOST_ADAPTERS 16
/* The driver model of Windows 11, which Direct3D 12 of this machine keeps to. */
#define DRIVER_MODEL 3000
#define FEATURE_LEVEL_11 0xb000

typedef struct adapter {
	adapter_face face;
	LONG held;
	IDXGIAdapter1 *of;
	DXGI_ADAPTER_DESC2 about;
	char name[384];
	/* Whether Direct3D 12 takes it: not asked yet, no or yes. */
	enum { NOT_ASKED, NO, YES } takes_d3d12;
} adapter;

typedef struct adapter_list {
	list_face face;
	LONG held;
	UINT32 count;
	adapter *all[MOST_ADAPTERS];
} adapter_list;

typedef struct wanted_notice {
	struct wanted_notice *next;
	UINT32 cookie;
} wanted_notice;

typedef struct factory {
	factory_face face;
	LONG held;
	UINT32 count, last_cookie;
	adapter *all[MOST_ADAPTERS];
	wanted_notice *wanted;
} factory;

static factory the_factory;
static CRITICAL_SECTION lock = {NULL, -1, 0, 0, 0, 0};

static void *memory(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
static void forget(void *gone) { HeapFree(GetProcessHeap(), 0, gone); }

/* ---- an adapter ---- */

static adapter *adapter_of(adapter_face *face) { return CONTAINING_RECORD(face, adapter, face); }

static ULONG WINAPI adapter_add(adapter_face *face) { return InterlockedIncrement(&adapter_of(face)->held); }
static ULONG WINAPI adapter_release(adapter_face *face)
{
	adapter *const self = adapter_of(face);
	const ULONG left = InterlockedDecrement(&self->held);
	if (left)
		return left;
	IDXGIAdapter1_Release(self->of);
	forget(self);
	return 0;
}

static HRESULT WINAPI adapter_query(adapter_face *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &adapter_id) || IsEqualGUID(iid, &adapter1_id) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	adapter_add(face);
	return S_OK;
}

static yes_or_no WINAPI adapter_is_valid(adapter_face *face) { return TRUE; }

static BOOL takes_d3d12(adapter *self)
{
	if (self->takes_d3d12 == NOT_ASKED) {
		const HMODULE library = LoadLibraryW(L"d3d12.dll");
		HRESULT (WINAPI *const create)(IUnknown *, UINT, REFIID, void **) = library ? (void *)GetProcAddress(library, "D3D12CreateDevice") : NULL;
		static const GUID device_id = {0x189819f1, 0x1db6, 0x4b57, {0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7}};
		/* With no place for the device it is only asked whether there could be one. */
		self->takes_d3d12 = create && SUCCEEDED(create((IUnknown *)self->of, FEATURE_LEVEL_11, &device_id, NULL)) ? YES : NO;
	}
	return self->takes_d3d12 == YES;
}

static yes_or_no WINAPI adapter_has_attribute(adapter_face *face, REFGUID attribute)
{
	if (IsEqualGUID(attribute, &has_d3d11) || IsEqualGUID(attribute, &is_gpu))
		return TRUE;
	return (IsEqualGUID(attribute, &has_d3d12) || IsEqualGUID(attribute, &has_d3d12_compute)) && takes_d3d12(adapter_of(face));
}

/* The size of a property, or 0 for none. */
static SIZE_T size_of_property(const adapter *self, UINT32 property)
{
	switch (property) {
	case PROPERTY_LUID: return sizeof(LUID);
	case PROPERTY_DRIVER_VERSION: return sizeof(LARGE_INTEGER);
	case PROPERTY_DESCRIPTION: return lstrlenA(self->name) + 1;
	case PROPERTY_HARDWARE_ID: return sizeof(hardware_id);
	case PROPERTY_DRIVER_MODEL: case PROPERTY_PHYSICAL_COUNT: case PROPERTY_ENGINE_COUNT: case PROPERTY_ENGINE_NAME: return sizeof(UINT32);
	case PROPERTY_COMPUTE_PREEMPTION: case PROPERTY_GRAPHICS_PREEMPTION: return sizeof(UINT32);
	case PROPERTY_ADAPTER_MEMORY: case PROPERTY_SYSTEM_MEMORY: case PROPERTY_SHARED_MEMORY: return sizeof(UINT64);
	case PROPERTY_ACG: case PROPERTY_IS_HARDWARE: case PROPERTY_IS_INTEGRATED: case PROPERTY_IS_DETACHABLE: return sizeof(yes_or_no);
	case PROPERTY_HARDWARE_PARTS: return sizeof(hardware_parts);
	default: return 0;
	}
}

static BOOL is_software(const adapter *self) { return self->about.Flags & DXGI_ADAPTER_FLAG_SOFTWARE; }

static yes_or_no WINAPI adapter_has_property(adapter_face *face, UINT32 property) { return property < PROPERTIES; }

static HRESULT WINAPI adapter_property_size(adapter_face *face, UINT32 property, SIZE_T *out)
{
	const SIZE_T size = size_of_property(adapter_of(face), property);
	if (!out)
		return E_POINTER;
	*out = size;
	return size ? S_OK : DXGI_ERROR_INVALID_CALL;
}

static HRESULT WINAPI adapter_property(adapter_face *face, UINT32 property, SIZE_T size, void *out)
{
	adapter *const self = adapter_of(face);
	const DXGI_ADAPTER_DESC2 *const about = &self->about;
	/* Two bytes do for a granularity, although four are asked for. */
	const SIZE_T needed = property == PROPERTY_COMPUTE_PREEMPTION || property == PROPERTY_GRAPHICS_PREEMPTION ? sizeof(UINT16) : size_of_property(self, property);
	union {
		LUID luid;
		LARGE_INTEGER version;
		hardware_id id;
		hardware_parts parts;
		UINT32 number;
		UINT16 small_number;
		UINT64 bytes;
		yes_or_no yes;
	} its = {0};
	if (!needed)
		return DXGI_ERROR_INVALID_CALL;
	if (!out)
		return E_POINTER;
	if (size < needed || property == PROPERTY_ENGINE_COUNT || property == PROPERTY_ENGINE_NAME) {
		if (property == PROPERTY_DESCRIPTION && size)
			*(char *)out = 0;
		return E_INVALIDARG;
	}
	switch (property) {
	case PROPERTY_LUID:
		its.luid = about->AdapterLuid;
		break;
	case PROPERTY_DRIVER_VERSION:
		IDXGIAdapter1_CheckInterfaceSupport(self->of, &IID_IDXGIDevice, &its.version);
		break;
	case PROPERTY_DESCRIPTION:
		memcpy(out, self->name, needed);
		return S_OK;
	case PROPERTY_HARDWARE_ID:
		its.id = (hardware_id){about->VendorId, about->DeviceId, about->SubSysId, about->Revision};
		break;
	case PROPERTY_HARDWARE_PARTS:
		its.parts = (hardware_parts){about->VendorId, about->DeviceId, about->SubSysId >> 16, about->SubSysId & 0xffff, about->Revision};
		break;
	case PROPERTY_DRIVER_MODEL:
		its.number = DRIVER_MODEL;
		break;
	case PROPERTY_PHYSICAL_COUNT:
		its.number = 1;
		break;
	case PROPERTY_COMPUTE_PREEMPTION:
		its.small_number = (UINT16)about->ComputePreemptionGranularity;
		break;
	case PROPERTY_GRAPHICS_PREEMPTION:
		its.small_number = (UINT16)about->GraphicsPreemptionGranularity;
		break;
	case PROPERTY_ADAPTER_MEMORY:
		its.bytes = about->DedicatedVideoMemory;
		break;
	case PROPERTY_SYSTEM_MEMORY:
		its.bytes = about->DedicatedSystemMemory;
		break;
	case PROPERTY_SHARED_MEMORY:
		its.bytes = about->SharedSystemMemory;
		break;
	case PROPERTY_ACG:
		its.yes = TRUE;
		break;
	case PROPERTY_IS_HARDWARE:
		its.yes = !is_software(self);
		break;
	case PROPERTY_IS_INTEGRATED:
		/* The memory of one that shares the machine's is not its own. */
		its.yes = !is_software(self) && about->DedicatedVideoMemory < about->SharedSystemMemory / 16;
		break;
	default:
		break;
	}
	memcpy(out, &its, needed);
	return S_OK;
}

/* Every adapter is one card with one engine that does all. */
static HRESULT WINAPI adapter_property_of(adapter_face *face, UINT32 property, SIZE_T in_size, const void *in, SIZE_T out_size, void *out)
{
	static const WCHAR name[] = L"3D";
	if (property != PROPERTY_ENGINE_COUNT && property != PROPERTY_ENGINE_NAME)
		return in || in_size ? E_INVALIDARG : adapter_property(face, property, out_size, out);
	if (!in || !out)
		return E_POINTER;
	if (out_size < sizeof(UINT32) || in_size < (property == PROPERTY_ENGINE_COUNT ? sizeof(UINT32) : sizeof(engine_name_place)) || *(const UINT32 *)in)
		return E_INVALIDARG;
	if (property == PROPERTY_ENGINE_COUNT) {
		*(UINT32 *)out = 1;
		return S_OK;
	}
	const engine_name_place *const where = in;
	if (where->engine)
		return E_INVALIDARG;
	*(UINT32 *)out = ARRAYSIZE(name);
	if (!where->name || where->size < ARRAYSIZE(name))
		return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
	memcpy(where->name, name, sizeof name);
	return S_OK;
}

static yes_or_no WINAPI adapter_has_state(adapter_face *face, UINT32 state) { return state <= STATE_MEMORY_USAGE; }

static HRESULT WINAPI adapter_state(adapter_face *face, UINT32 state, SIZE_T in_size, const void *in, SIZE_T out_size, void *out)
{
	IDXGIAdapter3 *newer;
	DXGI_QUERY_VIDEO_MEMORY_INFO its = {0};
	if (state > STATE_MEMORY_USAGE)
		return DXGI_ERROR_INVALID_CALL;
	if (!out)
		return E_POINTER;
	if (state == STATE_IS_UPDATING) {
		if (out_size < sizeof(yes_or_no))
			return E_INVALIDARG;
		*(yes_or_no *)out = FALSE;
		return S_OK;
	}
	const budget_place *const where = in;
	if (!where)
		return E_POINTER;
	if (in_size < sizeof *where || out_size < (state == STATE_MEMORY_BUDGET ? sizeof(memory_budget) : sizeof(memory_usage)) || where->group > DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL)
		return E_INVALIDARG;
	HRESULT status = IDXGIAdapter1_QueryInterface(adapter_of(face)->of, &IID_IDXGIAdapter3, (void **)&newer);
	if (FAILED(status))
		return status;
	status = IDXGIAdapter3_QueryVideoMemoryInfo(newer, where->node, where->group, &its);
	IDXGIAdapter3_Release(newer);
	if (SUCCEEDED(status) && state == STATE_MEMORY_USAGE)
		*(memory_usage *)out = (memory_usage){its.CurrentUsage, its.CurrentUsage};
	else if (SUCCEEDED(status))
		*(memory_budget *)out = (memory_budget){its.Budget, its.CurrentUsage, its.AvailableForReservation, its.CurrentReservation};
	return status;
}

static yes_or_no WINAPI adapter_can_set_state(adapter_face *face, UINT32 state) { return state == STATE_MEMORY_BUDGET; }

/* The one state a program sets is how much memory it wants kept for it. */
static HRESULT WINAPI adapter_set_state(adapter_face *face, UINT32 state, SIZE_T in_size, const void *in, SIZE_T data_size, const void *data)
{
	IDXGIAdapter3 *newer;
	if (state != STATE_MEMORY_BUDGET)
		return DXGI_ERROR_INVALID_CALL;
	const budget_place *const where = in;
	if (!where || !data)
		return E_POINTER;
	if (in_size < sizeof *where || data_size < sizeof(UINT64) || where->group > DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL)
		return E_INVALIDARG;
	HRESULT status = IDXGIAdapter1_QueryInterface(adapter_of(face)->of, &IID_IDXGIAdapter3, (void **)&newer);
	if (FAILED(status))
		return status;
	status = IDXGIAdapter3_SetVideoMemoryReservation(newer, where->node, where->group, *(const UINT64 *)data);
	IDXGIAdapter3_Release(newer);
	return status;
}

static HRESULT WINAPI adapter_factory(adapter_face *face, REFIID iid, void **out) { return DXCoreCreateAdapterFactory(iid, out); }

static const adapter_calls calls_of_adapter = {adapter_query, adapter_add, adapter_release, adapter_is_valid, adapter_has_attribute, adapter_has_property, adapter_property, adapter_property_size,
	adapter_has_state, adapter_state, adapter_can_set_state, adapter_set_state, adapter_factory, adapter_property_of};

static adapter *make_adapter(IDXGIAdapter1 *of)
{
	IDXGIAdapter2 *newer;
	adapter *const made = memory(sizeof *made);
	if (!made)
		return NULL;
	made->face.calls = &calls_of_adapter;
	made->held = 1;
	made->of = of;
	IDXGIAdapter1_AddRef(of);
	if (SUCCEEDED(IDXGIAdapter1_QueryInterface(of, &IID_IDXGIAdapter2, (void **)&newer))) {
		IDXGIAdapter2_GetDesc2(newer, &made->about);
		IDXGIAdapter2_Release(newer);
	} else {
		DXGI_ADAPTER_DESC1 about;
		IDXGIAdapter1_GetDesc1(of, &about);
		memcpy(&made->about, &about, sizeof about);
	}
	WideCharToMultiByte(CP_UTF8, 0, made->about.Description, -1, made->name, sizeof made->name, NULL, NULL);
	return made;
}

/* ---- a list of them ---- */

static adapter_list *list_of(list_face *face) { return CONTAINING_RECORD(face, adapter_list, face); }

static ULONG WINAPI list_add(list_face *face) { return InterlockedIncrement(&list_of(face)->held); }
static ULONG WINAPI list_release(list_face *face)
{
	adapter_list *const self = list_of(face);
	const ULONG left = InterlockedDecrement(&self->held);
	if (left)
		return left;
	for (UINT32 at = 0; at < self->count; ++at)
		adapter_release(&self->all[at]->face);
	forget(self);
	return 0;
}

static HRESULT WINAPI list_query(list_face *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &list_id) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	list_add(face);
	return S_OK;
}

static HRESULT WINAPI list_get(list_face *face, UINT32 index, REFIID iid, void **out)
{
	const adapter_list *const self = list_of(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return index < self->count ? adapter_query(&self->all[index]->face, iid, out) : E_INVALIDARG;
}
static UINT32 WINAPI list_count(list_face *face) { return list_of(face)->count; }
static yes_or_no WINAPI list_is_stale(list_face *face) { return FALSE; }
static HRESULT WINAPI list_factory(list_face *face, REFIID iid, void **out) { return DXCoreCreateAdapterFactory(iid, out); }

/* Whether a preference puts one before another: 1, 0 or -1 if the other comes first. */
static int before(const adapter *one, const adapter *other, UINT32 preference)
{
	const UINT64 its = one->about.DedicatedVideoMemory, others = other->about.DedicatedVideoMemory;
	const int software = is_software(other) - is_software(one), larger = (its > others) - (its < others);
	if (preference >= PREFERENCES)
		return 0;
	if (preference == PREFER_HARDWARE || software)
		return software;
	return preference == PREFER_PERFORMANCE ? larger : -larger;
}

static HRESULT WINAPI list_sort(list_face *face, UINT32 count, const UINT32 *preferences)
{
	adapter_list *const self = list_of(face);
	if (!count || !preferences)
		return E_INVALIDARG;
	for (UINT32 at = 1; at < self->count; ++at) {
		adapter *const moved = self->all[at];
		UINT32 to = at;
		for (; to; --to) {
			int order = 0;
			for (UINT32 which = 0; which < count && !order; ++which)
				order = before(moved, self->all[to - 1], preferences[which]);
			if (order <= 0)
				break;
			self->all[to] = self->all[to - 1];
		}
		self->all[to] = moved;
	}
	return S_OK;
}
static yes_or_no WINAPI list_can_prefer(list_face *face, UINT32 preference) { return preference < PREFERENCES; }

static const list_calls calls_of_list = {list_query, list_add, list_release, list_get, list_count, list_is_stale, list_factory, list_sort, list_can_prefer};

/* ---- the factory ---- */

static ULONG WINAPI factory_add(factory_face *face) { return InterlockedIncrement(&the_factory.held); }

static ULONG WINAPI factory_release(factory_face *face)
{
	EnterCriticalSection(&lock);
	const ULONG left = InterlockedDecrement(&the_factory.held);
	if (!left) {
		for (UINT32 at = 0; at < the_factory.count; ++at)
			adapter_release(&the_factory.all[at]->face);
		the_factory.count = 0;
		for (wanted_notice *gone; (gone = the_factory.wanted);) {
			the_factory.wanted = gone->next;
			forget(gone);
		}
	}
	LeaveCriticalSection(&lock);
	return left;
}

static HRESULT WINAPI factory_query(factory_face *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &factory_id) || IsEqualGUID(iid, &factory1_id) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	factory_add(face);
	return S_OK;
}

static adapter_list *make_list(void)
{
	adapter_list *const made = memory(sizeof *made);
	if (made) {
		made->face.calls = &calls_of_list;
		made->held = 1;
	}
	return made;
}
static void append(adapter_list *to, adapter *added)
{
	adapter_add(&added->face);
	to->all[to->count++] = added;
}
static HRESULT give(adapter_list *made, REFIID iid, void **out)
{
	const HRESULT status = list_query(&made->face, iid, out);
	list_release(&made->face);
	return status;
}

static HRESULT WINAPI factory_list(factory_face *face, UINT32 count, const GUID *attributes, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!count || !attributes)
		return E_INVALIDARG;
	adapter_list *const made = make_list();
	if (!made)
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < the_factory.count; ++at) {
		BOOL has = TRUE;
		for (UINT32 which = 0; which < count && has; ++which)
			has = adapter_has_attribute(&the_factory.all[at]->face, attributes + which);
		if (has)
			append(made, the_factory.all[at]);
	}
	return give(made, iid, out);
}

static HRESULT WINAPI factory_list_for(factory_face *face, UINT32 work, UINT32 runtimes, UINT32 kinds, REFIID iid, void **out)
{
	static const UINT32 fastest = PREFER_PERFORMANCE;
	if (!out)
		return E_POINTER;
	*out = NULL;
	adapter_list *const made = make_list();
	if (!made)
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < the_factory.count; ++at)
		if ((!kinds || kinds & KIND_GPU) && (!(runtimes & RUNTIME_D3D12) || takes_d3d12(the_factory.all[at])))
			append(made, the_factory.all[at]);
	/* These come with the one that does such work best first. */
	list_sort(&made->face, 1, &fastest);
	return give(made, iid, out);
}

static HRESULT WINAPI factory_by_luid(factory_face *face, const LUID *luid, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (UINT32 at = 0; at < the_factory.count; ++at) {
		const LUID its = the_factory.all[at]->about.AdapterLuid;
		if (its.LowPart == luid->LowPart && its.HighPart == luid->HighPart)
			return adapter_query(&the_factory.all[at]->face, iid, out);
	}
	return E_INVALIDARG;
}

static yes_or_no WINAPI factory_has_notice(factory_face *face, UINT32 type) { return type < NOTICES; }

/* No adapter comes or goes while a program runs, so that there is nothing to tell. */
static HRESULT WINAPI factory_want_notice(factory_face *face, IUnknown *object, UINT32 type, notice_call call, void *context, UINT32 *cookie)
{
	IUnknown *right;
	if (!call || !cookie)
		return E_POINTER;
	if (!object)
		return E_INVALIDARG;
	if (type >= NOTICES)
		return DXGI_ERROR_INVALID_CALL;
	if (FAILED(IUnknown_QueryInterface(object, type == NOTICE_LIST_STALE ? &list_id : &adapter_id, (void **)&right)))
		return E_INVALIDARG;
	IUnknown_Release(right);
	wanted_notice *const made = memory(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	EnterCriticalSection(&lock);
	*cookie = made->cookie = ++the_factory.last_cookie;
	made->next = the_factory.wanted;
	the_factory.wanted = made;
	LeaveCriticalSection(&lock);
	return S_OK;
}

static HRESULT WINAPI factory_unwant_notice(factory_face *face, UINT32 cookie)
{
	wanted_notice *gone = NULL;
	EnterCriticalSection(&lock);
	for (wanted_notice **at = &the_factory.wanted; *at; at = &(*at)->next)
		if ((*at)->cookie == cookie) {
			gone = *at;
			*at = gone->next;
			break;
		}
	LeaveCriticalSection(&lock);
	if (!gone)
		return E_INVALIDARG;
	forget(gone);
	return S_OK;
}

static const factory_calls calls_of_factory = {factory_query, factory_add, factory_release, factory_list, factory_by_luid, factory_has_notice, factory_want_notice, factory_unwant_notice, factory_list_for};

static HRESULT find_adapters(void)
{
	IDXGIFactory1 *from;
	IDXGIAdapter1 *found;
	const HMODULE library = LoadLibraryW(L"dxgi.dll");
	HRESULT (WINAPI *const create)(REFIID, void **) = library ? (void *)GetProcAddress(library, "CreateDXGIFactory1") : NULL;
	const HRESULT status = create ? create(&IID_IDXGIFactory1, (void **)&from) : HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
	if (FAILED(status))
		return status;
	for (UINT at = 0; the_factory.count < MOST_ADAPTERS && SUCCEEDED(IDXGIFactory1_EnumAdapters1(from, at, &found)); ++at) {
		adapter *const made = make_adapter(found);
		if (made)
			the_factory.all[the_factory.count++] = made;
		IDXGIAdapter1_Release(found);
	}
	IDXGIFactory1_Release(from);
	return S_OK;
}

HRESULT WINAPI DXCoreCreateAdapterFactory(REFIID iid, void **out)
{
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &factory_id) && !IsEqualGUID(iid, &factory1_id))
		return E_NOINTERFACE;
	EnterCriticalSection(&lock);
	if (!the_factory.held) {
		the_factory.face.calls = &calls_of_factory;
		status = find_adapters();
	}
	if (SUCCEEDED(status))
		status = factory_query(&the_factory.face, iid, out);
	LeaveCriticalSection(&lock);
	return status;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
