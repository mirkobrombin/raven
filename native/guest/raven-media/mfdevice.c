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

static HRESULT WINAPI manager_service(IMFDXGIDeviceManager *self, HANDLE handle, REFIID iid, void **out)
{
	device_manager *manager = (device_manager *)self;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&manager->lock);
	status = check_handle(manager, handle);
	if (SUCCEEDED(status))
		status = IUnknown_QueryInterface(manager->device, iid, out);
	LeaveCriticalSection(&manager->lock);
	return status;
}

static HRESULT WINAPI manager_lock(IMFDXGIDeviceManager *self, HANDLE handle, REFIID iid, void **out, WINBOOL block)
{
	device_manager *manager = (device_manager *)self;
	const DWORD thread = GetCurrentThreadId();
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&manager->lock);
	status = check_handle(manager, handle);
	while (SUCCEEDED(status) && manager->depth && manager->owner != thread) {
		if (!block)
			status = DXGI_VIDEO_DEVICE_LOCKED;
		else {
			SleepConditionVariableCS(&manager->unlocked, &manager->lock, INFINITE);
			status = check_handle(manager, handle);
		}
	}
	/* A handle holds the device once: locking it again before unlocking is a mistake of the program. */
	if (SUCCEEDED(status) && *place_of(manager, handle) == HANDLE_LOCKED)
		status = E_UNEXPECTED;
	if (SUCCEEDED(status))
		status = IUnknown_QueryInterface(manager->device, iid, out);
	if (SUCCEEDED(status)) {
		*place_of(manager, handle) = HANDLE_LOCKED;
		manager->owner = thread;
		++manager->depth;
	}
	LeaveCriticalSection(&manager->lock);
	return status;
}

static HRESULT WINAPI manager_open(IMFDXGIDeviceManager *self, HANDLE *out)
{
	device_manager *manager = (device_manager *)self;
	HRESULT status = S_OK;
	size_t index = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&manager->lock);
	while (index < manager->count && manager->handles[index] != HANDLE_FREE)
		++index;
	if (!manager->device)
		status = DXGI_DEVICE_NOT_INITIALIZED;
	else if (index == manager->count) {
		const size_t count = manager->count ? manager->count * 2 : 8;
		handle_state *handles = LocalAlloc(LPTR, count * sizeof *handles);
		if (!handles)
			status = E_OUTOFMEMORY;
		else {
			if (manager->count)
				memcpy(handles, manager->handles, manager->count * sizeof *handles);
			LocalFree(manager->handles);
			manager->handles = handles;
			manager->count = count;
		}
	}
	if (SUCCEEDED(status)) {
		manager->handles[index] = HANDLE_OPEN;
		*out = (HANDLE)(index + 1);
	}
	LeaveCriticalSection(&manager->lock);
	return status;
}

/* A new device makes the handles opened for the one before stale: their holders open them again. */
static HRESULT WINAPI manager_reset(IMFDXGIDeviceManager *self, IUnknown *device, UINT token)
{
	device_manager *manager = (device_manager *)self;
	IUnknown *before;
	if (!device || token != manager->token)
		return E_INVALIDARG;
	IUnknown_AddRef(device);
	EnterCriticalSection(&manager->lock);
	before = manager->device;
	manager->device = device;
	for (size_t index = 0; index < manager->count; ++index)
		if (manager->handles[index] != HANDLE_FREE)
			manager->handles[index] = HANDLE_STALE;
	manager->depth = 0;
	manager->owner = 0;
	WakeAllConditionVariable(&manager->unlocked);
	LeaveCriticalSection(&manager->lock);
	if (before)
		IUnknown_Release(before);
	return S_OK;
}

static HRESULT WINAPI manager_test(IMFDXGIDeviceManager *self, HANDLE handle)
{
	device_manager *manager = (device_manager *)self;
	HRESULT status;
	EnterCriticalSection(&manager->lock);
	status = check_handle(manager, handle);
	LeaveCriticalSection(&manager->lock);
	return status;
}

static HRESULT WINAPI manager_unlock(IMFDXGIDeviceManager *self, HANDLE handle, WINBOOL save)
{
	device_manager *manager = (device_manager *)self;
	handle_state *place;
	HRESULT status = S_OK;
	(void)save;
	EnterCriticalSection(&manager->lock);
	place = place_of(manager, handle);
	if (!place)
		status = E_HANDLE;
	else if (*place == HANDLE_LOCKED) {
		*place = HANDLE_OPEN;
		let_go(manager);
	} else if (*place == HANDLE_OPEN)
		status = E_INVALIDARG;
	LeaveCriticalSection(&manager->lock);
	return status;
}

static IMFDXGIDeviceManagerVtbl manager_table = {
	manager_query, manager_reference, manager_release, manager_close, manager_service, manager_lock, manager_open, manager_reset, manager_test, manager_unlock
};

__declspec(dllexport) HRESULT WINAPI MFCreateDXGIDeviceManager(UINT *token, IMFDXGIDeviceManager **out)
{
	static LONG last_token;
	device_manager *manager;
	if (!token || !out)
		return E_POINTER;
	*out = NULL;
	if (!(manager = LocalAlloc(LPTR, sizeof *manager)))
		return E_OUTOFMEMORY;
	manager->face.lpVtbl = &manager_table;
	manager->references = 1;
	manager->token = (GetTickCount() << 8) + (UINT)InterlockedIncrement(&last_token);
	InitializeCriticalSection(&manager->lock);
	InitializeConditionVariable(&manager->unlocked);
	*token = manager->token;
	*out = &manager->face;
	return S_OK;
}

/* The manager the whole process shares, there while someone holds it. */
static SRWLOCK shared_lock = SRWLOCK_INIT;
static IMFDXGIDeviceManager *shared;
static UINT shared_token;
static unsigned shared_holders;

__declspec(dllexport) HRESULT WINAPI MFLockDXGIDeviceManager(UINT *token, IMFDXGIDeviceManager **out)
{
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	AcquireSRWLockExclusive(&shared_lock);
	if (!shared)
		status = MFCreateDXGIDeviceManager(&shared_token, &shared);
	if (SUCCEEDED(status)) {
		++shared_holders;
		if (token)
			*token = shared_token;
		*out = shared;
		IMFDXGIDeviceManager_AddRef(shared);
	}
	ReleaseSRWLockExclusive(&shared_lock);
	return status;
}

__declspec(dllexport) HRESULT WINAPI MFUnlockDXGIDeviceManager(void)
{
	IMFDXGIDeviceManager *last = NULL;
	HRESULT status = S_OK;
	AcquireSRWLockExclusive(&shared_lock);
	if (!shared_holders)
		status = E_UNEXPECTED;
	else if (!--shared_holders) {
		last = shared;
		shared = NULL;
	}
	ReleaseSRWLockExclusive(&shared_lock);
	if (last)
		IMFDXGIDeviceManager_Release(last);
	return status;
}
