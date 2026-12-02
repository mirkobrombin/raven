/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager: the manager through which a window's drop targets are asked
 * for during a drag. A desktop window's comes from IDragDropManagerInterop::GetForWindow, the app's view's from GetForCurrentView; each
 * window has one, kept until the window is gone. It keeps the TargetRequested handlers and whether operations may run at once. Drags
 * reach Raven's windows through OLE (raven-shell's dragdrop.c), so no Windows Runtime drag asks a manager for a target here. */
#include "object.h"

static const IID iid_manager = {0x7d56d344, 0x8464, 0x4faf, {0xaa, 0x49, 0x37, 0xea, 0x6e, 0x2d, 0x7b, 0xd1}};
static const IID iid_manager_statics = {0x9542fdca, 0xda12, 0x4c1c, {0x8d, 0x06, 0x04, 0x1d, 0xb2, 0x97, 0x33, 0xc3}};
static const IID iid_manager_interop = {0x5ad8cba7, 0x4c01, 0x4dac, {0x90, 0x74, 0x82, 0x78, 0x94, 0x29, 0x2d, 0x63}};

struct manager {
	struct object base;
	struct manager *next;
	HWND window;
	SRWLOCK lock;
	struct handlers requested;
	boolean concurrent;
};

/* The managers of the windows, each holding the reference the list keeps. */
static SRWLOCK managers_lock = SRWLOCK_INIT;
static struct manager *managers;

static struct manager *manager_of(void *iface) { return (struct manager *)owner(iface); }

static HRESULT WINAPI manager_add_requested(void *iface, void *handler, INT64 *token)
{
	struct manager *self = manager_of(iface);
	AcquireSRWLockExclusive(&self->lock);
	const HRESULT hr = handlers_add(&self->requested, handler, token);
	ReleaseSRWLockExclusive(&self->lock);
	return hr;
}

static HRESULT WINAPI manager_remove_requested(void *iface, INT64 token)
{
	struct manager *self = manager_of(iface);
	AcquireSRWLockExclusive(&self->lock);
	const HRESULT hr = handlers_remove(&self->requested, token);
	ReleaseSRWLockExclusive(&self->lock);
	return hr;
}

static HRESULT WINAPI manager_concurrent(void *iface, boolean *out) { return answer_flag(out, manager_of(iface)->concurrent); }

static HRESULT WINAPI set_manager_concurrent(void *iface, boolean value)
{
	manager_of(iface)->concurrent = value;
	return S_OK;
}

TABLE(manager_table, 0, INSPECTABLE, (const void *)manager_add_requested, (const void *)manager_remove_requested,
	(const void *)manager_concurrent, (const void *)set_manager_concurrent);
static const struct face_iid manager_iids[] = {{&iid_manager, 0}, {NULL, 0}};

static void destroy_manager(struct object *base) { handlers_clear(&((struct manager *)base)->requested); }

static const struct kind manager_kind = {"CoreDragDropManager", L"Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager",
	manager_iids, destroy_manager};
