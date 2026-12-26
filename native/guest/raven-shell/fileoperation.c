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

static HRESULT path_of(IShellItem *item, WCHAR *out)
{
	WCHAR *text;
	const HRESULT status = item ? IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &text) : E_INVALIDARG;
	if (FAILED(status))
		return status;
	lstrcpynW(out, text, MAX_PATH);
	CoTaskMemFree(text);
	return S_OK;
}

/* A name nothing has yet: "name (2).txt" after "name.txt". */
static void free_name(WCHAR *path)
{
	WCHAR stem[MAX_PATH], extension[MAX_PATH];
	lstrcpynW(stem, path, MAX_PATH - 16);
	lstrcpynW(extension, PathFindExtensionW(path), MAX_PATH);
	PathRemoveExtensionW(stem);
	for (int number = 2; number < 10000 && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; ++number)
		if (wnsprintfW(path, MAX_PATH, L"%ls (%d)%ls", stem, number, extension) < 0)
			return;
}

/* The path an item will have after its step. */
static HRESULT place_of(const Operation *self, const Step *step, const WCHAR *from, WCHAR *out)
{
	HRESULT status = S_OK;
	if (step->action == RENAME) {
		lstrcpynW(out, from, MAX_PATH);
		PathRemoveFileSpecW(out);
	} else {
		status = path_of(step->folder, out);
	}
	if (FAILED(status))
		return status;
	const WCHAR *const name = step->name && *step->name ? step->name : PathFindFileNameW(from);
	if (lstrlenW(out) + lstrlenW(name) + 2 > MAX_PATH || !PathAppendW(out, name))
		return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
	if ((self->flags & FOF_RENAMEONCOLLISION) && lstrcmpiW(out, from))
		free_name(out);
	return S_OK;
}

static HRESULT make_new(const Step *step, const WCHAR *path)
{
	HANDLE file;
	if (step->attributes != INVALID_FILE_ATTRIBUTES && (step->attributes & FILE_ATTRIBUTE_DIRECTORY))
		return CreateDirectoryW(path, NULL) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
	if (step->template && *step->template) {
		WCHAR model[MAX_PATH];
		lstrcpynW(model, step->template, MAX_PATH);
		if (PathIsRelativeW(model)) {
			GetWindowsDirectoryW(model, MAX_PATH);
			PathAppendW(model, L"ShellNew");
			PathAppendW(model, step->template);
		}
		return CopyFileW(model, path, TRUE) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
	}
	file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, step->attributes ? step->attributes : FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	CloseHandle(file);
	return S_OK;
}

static HRESULT carry_out(Operation *self, const Step *step, IShellItem **made)
{
	static const UINT functions[] = {[RENAME] = FO_RENAME, [MOVE] = FO_MOVE, [COPY] = FO_COPY, [DELETE_ITEM] = FO_DELETE};
	int (WINAPI *const operate)(SHFILEOPSTRUCTW *) = raven_system_call("SHFileOperationW");
	/* The lists end in a null of their own. */
	WCHAR from[MAX_PATH + 1] = {0}, to[MAX_PATH + 1] = {0};
	HRESULT status = step->action == NEW_ITEM ? S_OK : path_of(step->item, from);
	if (SUCCEEDED(status) && step->action != DELETE_ITEM)
		status = place_of(self, step, from, to);
	if (FAILED(status))
		return status;
	if (step->action == NEW_ITEM) {
		status = make_new(step, to);
	} else {
		SHFILEOPSTRUCTW asked = {self->owner, functions[step->action], from, step->action == DELETE_ITEM ? NULL : to,
			(FILEOP_FLAGS)(self->flags & 0xffff)};
		int failure = GetFileAttributesW(from) == INVALID_FILE_ATTRIBUTES ? ERROR_FILE_NOT_FOUND : ERROR_CALL_NOT_IMPLEMENTED;
		if (failure != ERROR_FILE_NOT_FOUND && operate)
			failure = operate(&asked);
		if (asked.fAnyOperationsAborted || failure == ERROR_CANCELLED)
			self->aborted = TRUE;
		status = HRESULT_FROM_WIN32((DWORD)failure);
	}
	if (SUCCEEDED(status) && step->action != DELETE_ITEM && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES)
		raven_item_from_path(to, &IID_IShellItem, (void **)made);
	return status;
}

static HRESULT STDMETHODCALLTYPE operation_perform(IFileOperation *face)
{
	Operation *const self = SELF(face);
	HRESULT status = S_OK;
	UINT count = 0, done = 0;
	if (!self->first)
		return E_UNEXPECTED;
	for (const Step *step = self->first; step; step = step->next)
		++count;
	self->aborted = FALSE;
	for (const Listener *at = self->listeners; at; at = at->next)
		IFileOperationProgressSink_StartOperations(at->sink);
	for (const Step *step = self->first; step && !self->aborted; step = step->next) {
		IShellItem *made = NULL;
		HRESULT result = before(self, step);
		if (FAILED(result)) {
			self->aborted = TRUE;
			status = result;
			break;
		}
		result = carry_out(self, step, &made);
		if (FAILED(result) && SUCCEEDED(status))
			status = result;
		if (FAILED(after(self, step, result, made)))
			self->aborted = TRUE;
		if (made)
			IShellItem_Release(made);
		++done;
		for (const Listener *at = self->listeners; at; at = at->next)
			IFileOperationProgressSink_UpdateProgress(at->sink, count, done);
		if (FAILED(result) && (self->flags & FOFX_EARLYFAILURE))
			break;
	}
	for (const Listener *at = self->listeners; at; at = at->next)
		IFileOperationProgressSink_FinishOperations(at->sink, status);
	drop_steps(self);
	return status;
}

/* ---- the methods ---- */

static HRESULT STDMETHODCALLTYPE operation_advise(IFileOperation *face, IFileOperationProgressSink *sink, DWORD *cookie)
{
	Operation *const self = SELF(face);
	Listener *added;
	if (!sink || !cookie)
		return E_INVALIDARG;
	if (!(added = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *added)))
		return E_OUTOFMEMORY;
	IFileOperationProgressSink_AddRef(sink);
	added->sink = sink;
	added->cookie = *cookie = ++self->next_cookie;
	added->next = self->listeners;
	self->listeners = added;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE operation_unadvise(IFileOperation *face, DWORD cookie)
{
	for (Listener **at = &SELF(face)->listeners; *at; at = &(*at)->next)
		if ((*at)->cookie == cookie) {
			Listener *const found = *at;
			*at = found->next;
			IFileOperationProgressSink_Release(found->sink);
			HeapFree(GetProcessHeap(), 0, found);
			return S_OK;
		}
	return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE operation_flags(IFileOperation *face, DWORD flags)
{
	SELF(face)->flags = flags;
	return S_OK;
}

/* The runtime shows no progress of its own, so there is nowhere to put these. */
static HRESULT STDMETHODCALLTYPE operation_message(IFileOperation *face, LPCWSTR message) { return S_OK; }
static HRESULT STDMETHODCALLTYPE operation_dialog(IFileOperation *face, IOperationsProgressDialog *dialog) { return S_OK; }

/* Files keep no properties here but those the file system has. */
static HRESULT STDMETHODCALLTYPE operation_properties(IFileOperation *face, IPropertyChangeArray *properties) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE operation_apply(IFileOperation *face, IShellItem *item) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE operation_apply_all(IFileOperation *face, IUnknown *items) { return E_NOTIMPL; }

static HRESULT STDMETHODCALLTYPE operation_owner(IFileOperation *face, HWND owner)
{
	SELF(face)->owner = owner;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE operation_rename(IFileOperation *face, IShellItem *item, LPCWSTR name, IFileOperationProgressSink *sink)
{
	return item && name && *name ? add_step(SELF(face), RENAME, item, NULL, name, sink) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE operation_rename_all(IFileOperation *face, IUnknown *items, LPCWSTR name)
{
	return name && *name ? add_steps(SELF(face), RENAME, items, NULL, name) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE operation_move(IFileOperation *face, IShellItem *item, IShellItem *folder, LPCWSTR name, IFileOperationProgressSink *sink)
{
	return item && folder ? add_step(SELF(face), MOVE, item, folder, name, sink) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE operation_move_all(IFileOperation *face, IUnknown *items, IShellItem *folder)
{
	return folder ? add_steps(SELF(face), MOVE, items, folder, NULL) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE operation_copy(IFileOperation *face, IShellItem *item, IShellItem *folder, LPCWSTR name, IFileOperationProgressSink *sink)
{
	return item && folder ? add_step(SELF(face), COPY, item, folder, name, sink) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE operation_copy_all(IFileOperation *face, IUnknown *items, IShellItem *folder)
{
	return folder ? add_steps(SELF(face), COPY, items, folder, NULL) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE operation_delete(IFileOperation *face, IShellItem *item, IFileOperationProgressSink *sink)
{
	return item ? add_step(SELF(face), DELETE_ITEM, item, NULL, NULL, sink) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE operation_delete_all(IFileOperation *face, IUnknown *items)
{
	return add_steps(SELF(face), DELETE_ITEM, items, NULL, NULL);
}

static HRESULT STDMETHODCALLTYPE operation_new(IFileOperation *face, IShellItem *folder, DWORD attributes, LPCWSTR name, LPCWSTR template,
	IFileOperationProgressSink *sink)
{
	Operation *const self = SELF(face);
	Step **const place = self->last;
	HRESULT status = folder && name && *name ? add_step(self, NEW_ITEM, NULL, folder, name, sink) : E_INVALIDARG;
	if (SUCCEEDED(status)) {
		(*place)->attributes = attributes;
		status = raven_keep_text(&(*place)->template, template);
	}
	return status;
}

static HRESULT STDMETHODCALLTYPE operation_aborted(IFileOperation *face, WINBOOL *aborted)
{
	if (!aborted)
		return E_POINTER;
	*aborted = SELF(face)->aborted;
	return S_OK;
}

static const IFileOperationVtbl operation_methods = {UNKNOWN_METHODS, operation_advise, operation_unadvise, operation_flags, operation_message,
	operation_dialog, operation_properties, operation_owner, operation_apply, operation_apply_all, operation_rename, operation_rename_all,
	operation_move, operation_move_all, operation_copy, operation_copy_all, operation_delete, operation_delete_all, operation_new,
	operation_perform, operation_aborted};
static const FaceEntry operation_faces[] = {FACE(Operation, face, IID_IFileOperation, operation_methods), NO_FACE};

static void operation_end(Object *object)
{
	Operation *const self = (Operation *)object;
	drop_steps(self);
	while (self->listeners)
		operation_unadvise((IFileOperation *)&self->face, self->listeners->cookie);
}

HRESULT raven_make_file_operation(REFIID iid, void **out)
{
	Operation *const self = raven_new_object(sizeof *self, operation_faces, operation_end);
	if (self) {
		self->last = &self->first;
		self->flags = FOF_ALLOWUNDO | FOF_NOCONFIRMMKDIR;
	}
	return raven_hand_out(self, iid, out);
}
