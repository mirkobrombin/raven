/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the manager through which the parts of a media pipeline share one Direct3D device. */
#include "mfplat.h"

typedef enum { HANDLE_FREE, HANDLE_OPEN, HANDLE_LOCKED, HANDLE_STALE } handle_state;

typedef struct {
	IMFDXGIDeviceManager face;
	LONG references;
	UINT token;
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE unlocked;
	IUnknown *device;
	handle_state *handles; /* a handle is the number of its place, from 1 */
	size_t count;
	DWORD owner; /* the thread that has the device locked, as many times as `depth` */
	unsigned depth;
} device_manager;

static HRESULT WINAPI manager_query(IMFDXGIDeviceManager *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid_equal(iid, &IID_IUnknown) && !guid_equal(iid, &IID_IMFDXGIDeviceManager))
		return E_NOINTERFACE;
	*out = self;
	IMFDXGIDeviceManager_AddRef(self);
	return S_OK;
}

static ULONG WINAPI manager_reference(IMFDXGIDeviceManager *self) { return (ULONG)InterlockedIncrement(&((device_manager *)self)->references); }

static ULONG WINAPI manager_release(IMFDXGIDeviceManager *self)
{
	device_manager *manager = (device_manager *)self;
	const LONG left = InterlockedDecrement(&manager->references);
	if (left)
		return (ULONG)left;
	if (manager->device)
		IUnknown_Release(manager->device);
	DeleteCriticalSection(&manager->lock);
	LocalFree(manager->handles);
	LocalFree(manager);
	return 0;
}

/* With the lock held. */
static handle_state *place_of(device_manager *manager, HANDLE handle)
{
	const size_t number = (size_t)handle;
	return number && number <= manager->count && manager->handles[number - 1] != HANDLE_FREE ? &manager->handles[number - 1] : NULL;
}

static void let_go(device_manager *manager)
{
	if (!--manager->depth) {
		manager->owner = 0;
		WakeAllConditionVariable(&manager->unlocked);
	}
}

static HRESULT WINAPI manager_close(IMFDXGIDeviceManager *self, HANDLE handle)
{
	device_manager *manager = (device_manager *)self;
	handle_state *place;
	EnterCriticalSection(&manager->lock);
	if ((place = place_of(manager, handle))) {
		if (*place == HANDLE_LOCKED)
			let_go(manager);
		*place = HANDLE_FREE;
	}
	LeaveCriticalSection(&manager->lock);
	return place ? S_OK : E_HANDLE;
}

/* With the lock held: whether a handle still stands for the device the manager has. */
static HRESULT check_handle(device_manager *manager, HANDLE handle)
{
	const handle_state *place = place_of(manager, handle);
	if (!manager->device)
		return DXGI_DEVICE_NOT_INITIALIZED;
	return !place ? E_HANDLE : *place == HANDLE_STALE ? DXGI_NEW_VIDEO_DEVICE : S_OK;
}
