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
