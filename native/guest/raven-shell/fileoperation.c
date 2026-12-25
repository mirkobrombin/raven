/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the file operation object (CLSID_FileOperation). Copies, moves, renames, deletions and new files are collected
 * and carried out in order when the program says so, each through SHFileOperation, and the program is told before and after every one. */
#include "object.h"

typedef enum { RENAME, MOVE, COPY, DELETE_ITEM, NEW_ITEM } Action;

typedef struct Step {
	struct Step *next;
	Action action;
	IShellItem *item, *folder;
	WCHAR *name, *template;
	DWORD attributes;
	IFileOperationProgressSink *sink;
} Step;

typedef struct Listener {
	struct Listener *next;
	DWORD cookie;
	IFileOperationProgressSink *sink;
} Listener;

typedef struct {
	Object object;
	Face face;
	Step *first, **last;
	Listener *listeners;
	DWORD next_cookie, flags;
	HWND owner;
	BOOL aborted;
} Operation;

#define SELF(face) OBJECT_OF(Operation, face)

/* ---- what is to be done ---- */

static void drop_step(Step *step)
{
	if (step->item)
		IShellItem_Release(step->item);
	if (step->folder)
		IShellItem_Release(step->folder);
	if (step->sink)
		IFileOperationProgressSink_Release(step->sink);
	CoTaskMemFree(step->name);
	CoTaskMemFree(step->template);
	HeapFree(GetProcessHeap(), 0, step);
}

static void drop_steps(Operation *self)
{
	while (self->first) {
		Step *const step = self->first;
		self->first = step->next;
		drop_step(step);
	}
	self->last = &self->first;
}

static HRESULT add_step(Operation *self, Action action, IShellItem *item, IShellItem *folder, const WCHAR *name, IFileOperationProgressSink *sink)
{
	Step *const step = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *step);
	if (!step)
		return E_OUTOFMEMORY;
	step->action = action;
	if ((step->item = item))
		IShellItem_AddRef(item);
	if ((step->folder = folder))
		IShellItem_AddRef(folder);
	if ((step->sink = sink))
		IFileOperationProgressSink_AddRef(sink);
	if (FAILED(raven_keep_text(&step->name, name))) {
		drop_step(step);
		return E_OUTOFMEMORY;
	}
	*self->last = step;
	self->last = &step->next;
	return S_OK;
}

/* The items a program gives are an array, a data object, an enumerator or a single item. */
static HRESULT add_steps(Operation *self, Action action, IUnknown *items, IShellItem *folder, const WCHAR *name)
{
	IShellItemArray *array;
	IEnumShellItems *walk;
	IDataObject *data;
	IShellItem *item;
	HRESULT status;
	if (!items)
		return E_INVALIDARG;
	if (SUCCEEDED(IUnknown_QueryInterface(items, &IID_IShellItem, (void **)&item))) {
		status = add_step(self, action, item, folder, name, NULL);
		IShellItem_Release(item);
		return status;
	}
	if (SUCCEEDED(IUnknown_QueryInterface(items, &IID_IEnumShellItems, (void **)&walk))) {
		status = S_OK;
		while (SUCCEEDED(status) && IEnumShellItems_Next(walk, 1, &item, NULL) == S_OK) {
			status = add_step(self, action, item, folder, name, NULL);
			IShellItem_Release(item);
		}
		IEnumShellItems_Release(walk);
		return status;
	}
	status = IUnknown_QueryInterface(items, &IID_IShellItemArray, (void **)&array);
	if (FAILED(status) && SUCCEEDED(status = IUnknown_QueryInterface(items, &IID_IDataObject, (void **)&data))) {
		status = SHCreateShellItemArrayFromDataObject(data, &IID_IShellItemArray, (void **)&array);
		IDataObject_Release(data);
	}
	if (SUCCEEDED(status)) {
		DWORD count = 0;
		status = IShellItemArray_GetCount(array, &count);
		for (DWORD at = 0; SUCCEEDED(status) && at < count; ++at)
			if (SUCCEEDED(status = IShellItemArray_GetItemAt(array, at, &item))) {
				status = add_step(self, action, item, folder, name, NULL);
				IShellItem_Release(item);
			}
		IShellItemArray_Release(array);
	}
	return status;
}

/* ---- telling the program ---- */

static HRESULT tell_before(IFileOperationProgressSink *sink, const Step *step, DWORD flags)
{
	switch (step->action) {
	case RENAME:
		return IFileOperationProgressSink_PreRenameItem(sink, flags, step->item, step->name);
	case MOVE:
		return IFileOperationProgressSink_PreMoveItem(sink, flags, step->item, step->folder, step->name);
	case COPY:
		return IFileOperationProgressSink_PreCopyItem(sink, flags, step->item, step->folder, step->name);
	case DELETE_ITEM:
		return IFileOperationProgressSink_PreDeleteItem(sink, flags, step->item);
	default:
		return IFileOperationProgressSink_PreNewItem(sink, flags, step->folder, step->name);
	}
}

static HRESULT tell_after(IFileOperationProgressSink *sink, const Step *step, DWORD flags, HRESULT status, IShellItem *made)
{
	switch (step->action) {
	case RENAME:
		return IFileOperationProgressSink_PostRenameItem(sink, flags, step->item, step->name, status, made);
	case MOVE:
		return IFileOperationProgressSink_PostMoveItem(sink, flags, step->item, step->folder, step->name, status, made);
	case COPY:
		return IFileOperationProgressSink_PostCopyItem(sink, flags, step->item, step->folder, step->name, status, made);
	case DELETE_ITEM:
		return IFileOperationProgressSink_PostDeleteItem(sink, flags, step->item, status, made);
	default:
		return IFileOperationProgressSink_PostNewItem(sink, flags, step->folder, step->name, step->template, step->attributes, status, made);
	}
}

/* The listener of the item hears first, then those of the whole operation. One that fails keeps the item from being touched. */
static HRESULT before(const Operation *self, const Step *step)
{
	HRESULT status = step->sink ? tell_before(step->sink, step, TSF_NORMAL) : S_OK;
	for (const Listener *at = self->listeners; at && SUCCEEDED(status); at = at->next)
		status = tell_before(at->sink, step, TSF_NORMAL);
	return status;
}

static HRESULT after(const Operation *self, const Step *step, HRESULT result, IShellItem *made)
{
	HRESULT status = step->sink ? tell_after(step->sink, step, TSF_NORMAL, result, made) : S_OK;
	for (const Listener *at = self->listeners; at; at = at->next) {
		const HRESULT heard = tell_after(at->sink, step, TSF_NORMAL, result, made);
		if (SUCCEEDED(status))
			status = heard;
	}
	return status;
}

/* ---- doing it ---- */
