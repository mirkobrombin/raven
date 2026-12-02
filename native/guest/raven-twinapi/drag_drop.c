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

/* The window's manager, made the first time it is asked for; the managers of windows that are gone are let go on the way. */
static HRESULT window_manager(HWND window, REFIID iid, void **out)
{
	struct manager **link = &managers, *found = NULL, *gone = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!window || !IsWindow(window))
		return E_INVALIDARG;
	AcquireSRWLockExclusive(&managers_lock);
	while (*link) {
		struct manager *entry = *link;
		if (entry->window == window)
			found = entry;
		if (entry != found && !IsWindow(entry->window)) {
			*link = entry->next;
			entry->next = gone;
			gone = entry;
		} else
			link = &entry->next;
	}
	if (!found) {
		static const void *const *const tables[] = {manager_table.slots};
		if ((found = make(sizeof *found, &manager_kind, tables, 1))) {
			found->window = window;
			InitializeSRWLock(&found->lock);
			found->next = managers;
			managers = found;
		}
	}
	ReleaseSRWLockExclusive(&managers_lock);
	while (gone) {
		struct manager *next = gone->next;
		release(face_of(&gone->base, 0));
		gone = next;
	}
	return found ? object_query(face_of(&found->base, 0), iid, out) : E_OUTOFMEMORY;
}

static HRESULT WINAPI interop_for_window(void *iface, HWND window, REFIID iid, void **out) { return window_manager(window, iid, out); }

/* GetForCurrentView: the manager of the app's view, on the thread that runs it, and an error anywhere else. */
static HRESULT WINAPI statics_for_view(void *iface, void **out)
{
	const HWND window = application_window();
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!window || GetWindowThreadProcessId(window, NULL) != GetCurrentThreadId())
		return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	return window_manager(window, &iid_manager, out);
}

TABLE(class_factory_table, 0, FACTORY);
TABLE(class_statics_table, 1, INSPECTABLE, (const void *)statics_for_view);
TABLE(class_interop_table, 2, INSPECTABLE, (const void *)interop_for_window);
static const struct face_iid class_iids[] = {{&iid_factory, 0}, {&iid_manager_statics, 1}, {&iid_manager_interop, 2}, {NULL, 0}};
static const struct kind class_kind = {"CoreDragDropManager", L"Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager",
	class_iids, NULL};
struct object drag_drop_manager_class = {{class_factory_table.slots, class_statics_table.slots, class_interop_table.slots}, &class_kind, 1};
