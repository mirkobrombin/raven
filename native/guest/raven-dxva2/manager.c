/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The device manager of dxva2.dll, through which the parts of a player share one Direct3D 9 device. Each part has a handle, which a new device
 * makes stale, and holds the device while it draws. Whether the device decodes video is for the device to say. */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <dxva2api.h>

#define EXPORT __declspec(dllexport)

struct opened {
	struct opened *next;
	IDirect3DStateBlock9 *state;
	BOOL stale;
	DWORD held;
};

struct manager {
	IDirect3DDeviceManager9 face;
	LONG references;
	UINT token;
	SRWLOCK lock;
	CONDITION_VARIABLE freed;
	IDirect3DDevice9 *device;
	struct opened *handles;
	DWORD owner, held;
};

static const GUID unknown_id = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID manager_id = {0xa0cade0f, 0x06d5, 0x4cf4, {0xa1, 0xc7, 0xf3, 0xcd, 0xd7, 0x25, 0xaa, 0x75}};

static BOOL same(const GUID *one, const GUID *other)
{
	const DWORD *const a = (const DWORD *)one, *const b = (const DWORD *)other;

	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static struct manager *from(IDirect3DDeviceManager9 *face) { return CONTAINING_RECORD(face, struct manager, face); }

static struct opened *find(const struct manager *manager, HANDLE handle)
{
	struct opened *at = manager->handles;

	while (at && at != handle)
		at = at->next;
	return at;
}

static void drop_state(struct opened *opened)
{
	if (opened->state)
		IDirect3DStateBlock9_Release(opened->state);
	opened->state = NULL;
}

static HRESULT STDMETHODCALLTYPE query_interface(IDirect3DDeviceManager9 *face, REFIID id, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(id, &unknown_id) && !same(id, &manager_id))
		return E_NOINTERFACE;
	*out = face;
	IDirect3DDeviceManager9_AddRef(face);
	return S_OK;
}

static ULONG STDMETHODCALLTYPE add_reference(IDirect3DDeviceManager9 *face) { return InterlockedIncrement(&from(face)->references); }

static ULONG STDMETHODCALLTYPE release_reference(IDirect3DDeviceManager9 *face)
{
	struct manager *const manager = from(face);
	const ULONG left = InterlockedDecrement(&manager->references);

	if (left)
		return left;
	while (manager->handles) {
		struct opened *const opened = manager->handles;

		manager->handles = opened->next;
		drop_state(opened);
		HeapFree(GetProcessHeap(), 0, opened);
	}
	if (manager->device)
		IDirect3DDevice9_Release(manager->device);
	HeapFree(GetProcessHeap(), 0, manager);
	return 0;
}

static HRESULT STDMETHODCALLTYPE reset_device(IDirect3DDeviceManager9 *face, IDirect3DDevice9 *device, UINT token)
{
	struct manager *const manager = from(face);
	IDirect3DDevice9 *old;
	struct opened *at;

	if (!device || token != manager->token)
		return E_INVALIDARG;
	IDirect3DDevice9_AddRef(device);
	AcquireSRWLockExclusive(&manager->lock);
	old = manager->device;
	manager->device = device;
	for (at = manager->handles; at; at = at->next) {
		at->stale = TRUE;
		at->held = 0;
		drop_state(at);
	}
	manager->owner = manager->held = 0;
	ReleaseSRWLockExclusive(&manager->lock);
	/* Whoever waits for the old device learns that there is a new one. */
	WakeAllConditionVariable(&manager->freed);
	if (old)
		IDirect3DDevice9_Release(old);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE open_handle(IDirect3DDeviceManager9 *face, HANDLE *out)
{
	struct manager *const manager = from(face);
	struct opened *opened;
	HRESULT status = S_OK;

	if (!out)
		return E_POINTER;
	*out = NULL;
	opened = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *opened);
	if (!opened)
		return E_OUTOFMEMORY;
	AcquireSRWLockExclusive(&manager->lock);
	if (manager->device) {
		opened->next = manager->handles;
		manager->handles = opened;
		*out = opened;
	} else {
		status = DXVA2_E_NOT_INITIALIZED;
	}
	ReleaseSRWLockExclusive(&manager->lock);
	if (FAILED(status))
		HeapFree(GetProcessHeap(), 0, opened);
	return status;
}

/* Gives back what a handle holds; called with the lock held. */
static void let_go(struct manager *manager, struct opened *opened, DWORD times)
{
	opened->held -= times;
	manager->held -= times;
	if (!manager->held)
		manager->owner = 0;
}

static HRESULT STDMETHODCALLTYPE close_handle(IDirect3DDeviceManager9 *face, HANDLE handle)
{
	struct manager *const manager = from(face);
	struct opened **at, *opened;

	AcquireSRWLockExclusive(&manager->lock);
	for (at = &manager->handles; *at && *at != handle; at = &(*at)->next)
		;
	opened = *at;
	if (opened) {
		*at = opened->next;
		let_go(manager, opened, opened->held);
	}
	ReleaseSRWLockExclusive(&manager->lock);
	if (!opened)
		return E_HANDLE;
	WakeAllConditionVariable(&manager->freed);
	drop_state(opened);
	HeapFree(GetProcessHeap(), 0, opened);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE test_device(IDirect3DDeviceManager9 *face, HANDLE handle)
{
	struct manager *const manager = from(face);
	const struct opened *opened;
	HRESULT status;

	AcquireSRWLockShared(&manager->lock);
	opened = find(manager, handle);
	status = !opened ? E_HANDLE : opened->stale ? DXVA2_E_NEW_VIDEO_DEVICE : S_OK;
	ReleaseSRWLockShared(&manager->lock);
	return status;
}

static HRESULT STDMETHODCALLTYPE lock_device(IDirect3DDeviceManager9 *face, HANDLE handle, IDirect3DDevice9 **out, WINBOOL block)
{
	struct manager *const manager = from(face);
	const DWORD self = GetCurrentThreadId();
	IDirect3DStateBlock9 *state = NULL;
	struct opened *opened;
	HRESULT status = S_OK;

	if (!out)
		return E_POINTER;
	*out = NULL;
	AcquireSRWLockExclusive(&manager->lock);
	/* The handle may be closed or become stale while the thread waits. */
	while ((opened = find(manager, handle)) && !opened->stale && manager->held && manager->owner != self && block)
		SleepConditionVariableSRW(&manager->freed, &manager->lock, INFINITE, 0);
	if (!opened) {
		status = E_HANDLE;
	} else if (opened->stale) {
		status = DXVA2_E_NEW_VIDEO_DEVICE;
	} else if (manager->held && manager->owner != self) {
		status = DXVA2_E_VIDEO_DEVICE_LOCKED;
	} else {
		manager->owner = self;
		++manager->held;
		++opened->held;
		IDirect3DDevice9_AddRef(manager->device);
		*out = manager->device;
		state = opened->state;
		opened->state = NULL;
	}
	ReleaseSRWLockExclusive(&manager->lock);
	if (state) {
		IDirect3DStateBlock9_Apply(state);
		IDirect3DStateBlock9_Release(state);
	}
	return status;
}

static HRESULT STDMETHODCALLTYPE unlock_device(IDirect3DDeviceManager9 *face, HANDLE handle, WINBOOL save)
{
	struct manager *const manager = from(face);
	IDirect3DStateBlock9 *state = NULL;
	IDirect3DDevice9 *device = NULL;
	struct opened *opened;
	HRESULT status = S_OK;

	AcquireSRWLockShared(&manager->lock);
	opened = find(manager, handle);
	if (!opened)
		status = E_HANDLE;
	else if (opened->stale)
		status = DXVA2_E_NEW_VIDEO_DEVICE;
	else if (!opened->held)
		status = E_INVALIDARG;
	else if (save) {
		device = manager->device;
		IDirect3DDevice9_AddRef(device);
	}
	ReleaseSRWLockShared(&manager->lock);
	if (FAILED(status))
		return status;
	/* The state is read while the device is still held, and given back when the handle next locks it. */
	if (device) {
		status = IDirect3DDevice9_CreateStateBlock(device, D3DSBT_ALL, &state);
		if (FAILED(status))
			state = NULL;
		IDirect3DDevice9_Release(device);
	}
	AcquireSRWLockExclusive(&manager->lock);
	opened = find(manager, handle);
	if (opened && opened->held) {
		IDirect3DStateBlock9 *const old = opened->state;

		opened->state = state;
		state = old;
		let_go(manager, opened, 1);
	}
	ReleaseSRWLockExclusive(&manager->lock);
	WakeAllConditionVariable(&manager->freed);
	if (state)
		IDirect3DStateBlock9_Release(state);
	return status;
}

EXPORT HRESULT WINAPI DXVA2CreateVideoService(IDirect3DDevice9 *device, REFIID id, void **out)
{
	if (!device || !id || !out)
		return E_INVALIDARG;
	*out = NULL;
	return IDirect3DDevice9_QueryInterface(device, id, out);
}

static HRESULT STDMETHODCALLTYPE get_video_service(IDirect3DDeviceManager9 *face, HANDLE handle, REFIID id, void **out)
{
	struct manager *const manager = from(face);
	IDirect3DDevice9 *device = NULL;
	const struct opened *opened;
	HRESULT status = S_OK;

	AcquireSRWLockShared(&manager->lock);
	opened = find(manager, handle);
	if (!opened) {
		status = E_HANDLE;
	} else if (opened->stale) {
		status = DXVA2_E_NEW_VIDEO_DEVICE;
	} else {
		device = manager->device;
		IDirect3DDevice9_AddRef(device);
	}
	ReleaseSRWLockShared(&manager->lock);
	if (!device)
		return status;
	status = DXVA2CreateVideoService(device, id, out);
	IDirect3DDevice9_Release(device);
	return status;
}

static IDirect3DDeviceManager9Vtbl methods = {query_interface, add_reference, release_reference, reset_device, open_handle, close_handle, test_device,
	lock_device, unlock_device, get_video_service};

EXPORT HRESULT WINAPI DXVA2CreateDirect3DDeviceManager9(UINT *token, IDirect3DDeviceManager9 **out)
{
	static LONG last_token;
	struct manager *manager;

	if (!token || !out)
		return E_INVALIDARG;
	*out = NULL;
	manager = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *manager);
	if (!manager)
		return E_OUTOFMEMORY;
	manager->face.lpVtbl = &methods;
	manager->references = 1;
	manager->token = *token = InterlockedIncrement(&last_token);
	*out = &manager->face;
	return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	return TRUE;
}
