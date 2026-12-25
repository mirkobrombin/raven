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
