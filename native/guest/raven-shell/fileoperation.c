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
