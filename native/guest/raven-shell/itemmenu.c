/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the menu of files and folders, with the verbs their class has in the registry, those of every file and what the
 * folder adds to them. */
#include "association.h"

enum { MOST_VERBS = 32, VERB_LENGTH = 64 };

typedef struct {
	IContextMenu face;
	LONG references;
	HWND window;
	IShellFolder *folder;
	IContextMenuCB *callback;
	IDataObject *data;
	/* The class of the first item, whose verbs the menu has, and the paths of them all, each with its null. */
	HKEY class;
	WCHAR *paths;
	UINT path_count;
	BOOL directory;
	WCHAR verbs[MOST_VERBS][VERB_LENGTH];
	UINT verb_count, registered, added;
} item_menu;

static HRESULT WINAPI menu_query(IContextMenu *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IContextMenu))
		return E_NOINTERFACE;
	*out = face;
	InterlockedIncrement(&((item_menu *)face)->references);
	return S_OK;
}

static ULONG WINAPI menu_reference(IContextMenu *face) { return InterlockedIncrement(&((item_menu *)face)->references); }

static ULONG WINAPI menu_release(IContextMenu *face)
{
	item_menu *const self = (item_menu *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->folder)
			IShellFolder_Release(self->folder);
		if (self->callback)
			IContextMenuCB_Release(self->callback);
		if (self->data)
			IDataObject_Release(self->data);
		if (self->class)
			RegCloseKey(self->class);
		if (self->paths)
			HeapFree(GetProcessHeap(), 0, self->paths);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static int verb_index(const item_menu *self, const WCHAR *verb)
{
	for (UINT index = 0; index < self->verb_count; ++index)
		if (!lstrcmpiW(self->verbs[index], verb))
			return (int)index;
	return -1;
}

static void add_verb(item_menu *self, const WCHAR *verb)
{
	if (self->verb_count < MOST_VERBS && lstrlenW(verb) < VERB_LENGTH && verb_index(self, verb) < 0)
		lstrcpyW(self->verbs[self->verb_count++], verb);
}

/* The verbs of the class, "open" before the others, then those of every file. */
static void find_verbs(item_menu *self)
{
	WCHAR name[VERB_LENGTH];
	HKEY shell;
	if (self->path_count)
		add_verb(self, L"open");
	if (self->class && !RegOpenKeyExW(self->class, L"shell", 0, KEY_READ, &shell)) {
		DWORD size = ARRAYSIZE(name);
		for (DWORD index = 0; !RegEnumKeyExW(shell, index, name, &size, NULL, NULL, NULL, NULL); ++index, size = ARRAYSIZE(name))
			add_verb(self, name);
		RegCloseKey(shell);
	}
	self->registered = self->verb_count;
	if (!self->path_count)
		return;
	add_verb(self, L"copy");
	add_verb(self, L"delete");
	add_verb(self, L"rename");
}

static void verb_label(const item_menu *self, UINT index, WCHAR *out)
{
	static const struct { const WCHAR *verb, *label; } known[] = {
		{L"open", L"&Open"}, {L"edit", L"&Edit"}, {L"print", L"&Print"}, {L"explore", L"E&xplore"}, {L"runas", L"Run as &administrator"},
		{L"play", L"&Play"}, {L"copy", L"&Copy"}, {L"delete", L"&Delete"}, {L"rename", L"Rena&me"},
	};
	const WCHAR *const verb = self->verbs[index];
	WCHAR path[VERB_LENGTH + 8] = L"shell\\";
	DWORD size = 128 * sizeof(WCHAR);
	lstrcatW(path, verb);
	out[0] = 0;
	if (index < self->registered && self->class && ((!RegGetValueW(self->class, path, L"MUIVerb", RRF_RT_REG_SZ, NULL, out, &size) && *out) ||
		(size = 128 * sizeof(WCHAR), !RegGetValueW(self->class, path, NULL, RRF_RT_REG_SZ, NULL, out, &size) && *out))) {
		WCHAR text[128];
		if (*out == L'@' && SUCCEEDED(SHLoadIndirectString(out, text, ARRAYSIZE(text), NULL)))
			lstrcpyW(out, text);
		return;
	}
	for (UINT at = 0; at < ARRAYSIZE(known); ++at)
		if (!lstrcmpiW(verb, known[at].verb)) {
			lstrcpyW(out, known[at].label);
			return;
		}
	lstrcpyW(out, verb);
}

static HRESULT WINAPI menu_fill(IContextMenu *face, HMENU menu, UINT at, UINT first, UINT last, UINT flags)
{
	item_menu *const self = (item_menu *)face;
	WCHAR label[128];
	UINT used = 0;
	if (!menu || first > last)
		return E_INVALIDARG;
	for (UINT index = 0; index < self->verb_count && first + index <= last; ++index) {
		if ((flags & CMF_DEFAULTONLY) && index)
			break;
		if ((flags & CMF_NOVERBS) && index < self->registered)
			continue;
		if ((flags & CMF_VERBSONLY) && index >= self->registered)
			break;
		if (!(flags & CMF_CANRENAME) && !lstrcmpiW(self->verbs[index], L"rename"))
			continue;
		if (index == self->registered && index)
			InsertMenuW(menu, at++, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
		verb_label(self, index, label);
		InsertMenuW(menu, at++, MF_BYPOSITION | MF_STRING, first + index, label);
		if (!index && !(flags & CMF_NODEFAULT))
			SetMenuDefaultItem(menu, first, FALSE);
		used = index + 1;
	}
	if (self->callback && !(flags & (CMF_DEFAULTONLY | CMF_VERBSONLY)) && first + self->verb_count <= last) {
		QCMINFO more = {menu, at, first + self->verb_count, last, NULL};
		if (SUCCEEDED(IContextMenuCB_CallBack(self->callback, self->folder, self->window, self->data, DFM_MERGECONTEXTMENU, flags, (LPARAM)&more)) &&
			more.idCmdFirst > first + self->verb_count) {
			self->added = more.idCmdFirst - first - self->verb_count;
			used = self->verb_count + self->added;
		}
	}
	return MAKE_HRESULT(SEVERITY_SUCCESS, 0, used);
}

/* The command of a verb with a file in it: %1 and %L stand for the file, %* for nothing. */
static HRESULT run_command(const item_menu *self, const WCHAR *verb, const WCHAR *file, const CMINVOKECOMMANDINFO *how)
{
	WCHAR path[VERB_LENGTH + 24] = L"shell\\", command[1024], *line;
	DWORD size = sizeof command;
	UINT length = 0;
	BOOL named = FALSE;
	lstrcatW(path, verb);
	lstrcatW(path, L"\\command");
	if (!self->class || RegGetValueW(self->class, path, NULL, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, command, &size) || !*command)
		return HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
	const UINT room = lstrlenW(command) + 2 * lstrlenW(file) + 8;
	if (!(line = HeapAlloc(GetProcessHeap(), 0, room * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	for (const WCHAR *at = command; *at; ++at) {
		if (*at != L'%' || !at[1]) {
			line[length++] = *at;
			continue;
		}
		++at;
		if ((*at == L'1' || *at == L'l' || *at == L'L') && !named) {
			lstrcpyW(line + length, file);
			length += lstrlenW(file);
			named = TRUE;
		} else if (*at != L'*') {
			line[length++] = L'%';
			line[length++] = *at;
		}
	}
	line[length] = 0;
	if (!named) {
		lstrcatW(line, L" \"");
		lstrcatW(line, file);
		lstrcatW(line, L"\"");
	}
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION process;
	startup.dwFlags = STARTF_USESHOWWINDOW;
	startup.wShowWindow = (WORD)how->nShow;
	const BOOL started = CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process);
	const HRESULT status = started ? S_OK : HRESULT_FROM_WIN32(GetLastError());
	if (started) {
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
	}
	HeapFree(GetProcessHeap(), 0, line);
	return status;
}

static HRESULT delete_files(const item_menu *self, const CMINVOKECOMMANDINFO *how)
{
	int (WINAPI *const operate)(SHFILEOPSTRUCTW *) = raven_system_call("SHFileOperationW");
	SHFILEOPSTRUCTW operation = {how->hwnd, FO_DELETE, self->paths, NULL, FOF_ALLOWUNDO};
	if (how->fMask & CMIC_MASK_FLAG_NO_UI)
		operation.fFlags |= FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
	if (!operate)
		return E_NOTIMPL;
	const int status = operate(&operation);
	return status ? HRESULT_FROM_WIN32(status) : operation.fAnyOperationsAborted ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : S_OK;
}

static HRESULT open_file(const WCHAR *file, const CMINVOKECOMMANDINFO *how)
{
	BOOL (WINAPI *const execute)(SHELLEXECUTEINFOW *) = raven_system_call("ShellExecuteExW");
	SHELLEXECUTEINFOW target = {sizeof target};
	target.fMask = how->fMask & CMIC_MASK_FLAG_NO_UI ? SEE_MASK_FLAG_NO_UI : 0;
	target.hwnd = how->hwnd;
	target.lpFile = file;
	target.nShow = how->nShow;
	if (!execute)
		return E_NOTIMPL;
	return execute(&target) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

static HRESULT WINAPI menu_invoke(IContextMenu *face, CMINVOKECOMMANDINFO *how)
{
	item_menu *const self = (item_menu *)face;
	WCHAR verb[VERB_LENGTH];
	int index;
	if (!how || how->cbSize < sizeof *how)
		return E_INVALIDARG;
	if (IS_INTRESOURCE(how->lpVerb) && !((how->fMask & CMIC_MASK_UNICODE) && !how->lpVerb && how->cbSize >= sizeof(CMINVOKECOMMANDINFOEX) &&
		!IS_INTRESOURCE(((CMINVOKECOMMANDINFOEX *)how)->lpVerbW))) {
		index = LOWORD(how->lpVerb);
		if ((UINT)index >= self->verb_count)
			return self->callback && (UINT)index < self->verb_count + self->added ? IContextMenuCB_CallBack(self->callback, self->folder, self->window,
				self->data, DFM_INVOKECOMMAND, index - self->verb_count, 0) : E_INVALIDARG;
	} else {
		if ((how->fMask & CMIC_MASK_UNICODE) && how->cbSize >= sizeof(CMINVOKECOMMANDINFOEX) && !IS_INTRESOURCE(((CMINVOKECOMMANDINFOEX *)how)->lpVerbW))
			lstrcpynW(verb, ((CMINVOKECOMMANDINFOEX *)how)->lpVerbW, ARRAYSIZE(verb));
		else if (!MultiByteToWideChar(CP_ACP, 0, how->lpVerb, -1, verb, ARRAYSIZE(verb)))
			return E_INVALIDARG;
		if ((index = verb_index(self, verb)) < 0)
			return E_INVALIDARG;
	}
	const WCHAR *const name = self->verbs[index];
	if ((UINT)index >= self->registered) {
		const WPARAM command = !lstrcmpiW(name, L"copy") ? DFM_CMD_COPY : !lstrcmpiW(name, L"delete") ? DFM_CMD_DELETE : 0;
		if (command && self->callback && IContextMenuCB_CallBack(self->callback, self->folder, self->window, self->data, DFM_INVOKECOMMAND, command, 0) == S_OK)
			return S_OK;
		if (command == DFM_CMD_COPY)
			return self->data ? OleSetClipboard(self->data) : E_FAIL;
		/* The view renames an item, as it is the one that shows its name. */
		return command == DFM_CMD_DELETE ? delete_files(self, how) : E_NOTIMPL;
	}
	HRESULT status = S_OK;
	const WCHAR *file = self->paths;
	for (UINT at = 0; at < self->path_count && SUCCEEDED(status); ++at, file += lstrlenW(file) + 1) {
		status = lstrcmpiW(name, L"open") ? run_command(self, name, file, how) : open_file(file, how);
	}
	return status;
}

static HRESULT WINAPI menu_string(IContextMenu *face, UINT_PTR id, UINT kind, UINT *reserved, CHAR *out, UINT room)
{
	item_menu *const self = (item_menu *)face;
	const BOOL known = id < self->verb_count;
	WCHAR text[128];
	if (kind == GCS_VALIDATEA || kind == GCS_VALIDATEW)
		return known || id < self->verb_count + self->added ? S_OK : S_FALSE;
	if (!known || !out || !room)
		return E_INVALIDARG;
	if (kind == GCS_VERBA || kind == GCS_VERBW)
		lstrcpyW(text, self->verbs[id]);
	else if (kind == GCS_HELPTEXTA || kind == GCS_HELPTEXTW)
		verb_label(self, (UINT)id, text);
	else
		return E_INVALIDARG;
	if (kind & GCS_UNICODE) {
		if ((UINT)lstrlenW(text) >= room)
			return E_INVALIDARG;
		lstrcpyW((WCHAR *)out, text);
		return S_OK;
	}
	return WideCharToMultiByte(CP_ACP, 0, text, -1, out, room, NULL, NULL) ? S_OK : E_INVALIDARG;
}

static const IContextMenuVtbl menu_table = {menu_query, menu_reference, menu_release, menu_fill, menu_invoke, menu_string};

/* The paths of the items one after the other, with one more null at the end, as a file operation takes them. */
static HRESULT collect_paths(item_menu *self, UINT count, PCUITEMID_CHILD_ARRAY items)
{
	PathList list = {0};
	for (UINT index = 0; index < count; ++index) {
		STRRET name;
		WCHAR path[MAX_PATH];
		HRESULT status = IShellFolder_GetDisplayNameOf(self->folder, items[index], SHGDN_FORPARSING, &name);
		if (SUCCEEDED(status))
			status = StrRetToBufW(&name, items[index], path, MAX_PATH);
		if (SUCCEEDED(status) && !raven_add_path(&list, path))
			status = E_OUTOFMEMORY;
		if (FAILED(status)) {
			if (list.text)
				HeapFree(GetProcessHeap(), 0, list.text);
			return status;
		}
	}
	/* The list ends in two nulls already, as SHFileOperation asks for. */
	self->paths = list.text;
	self->path_count = list.count;
	return S_OK;
}

static HKEY class_of(item_menu *self, const DEFCONTEXTMENU *given)
{
	IQueryAssociations *found;
	HKEY key = NULL;
	if (given->cKeys && given->aKeys && given->aKeys[0])
		return RegOpenKeyExW(given->aKeys[0], NULL, 0, KEY_READ, &key) ? NULL : key;
	if (given->punkAssociationInfo && SUCCEEDED(IUnknown_QueryInterface(given->punkAssociationInfo, &IID_IQueryAssociations, (void **)&found))) {
		found->lpVtbl->GetKey(found, 0, ASSOCKEY_CLASS, NULL, &key);
		found->lpVtbl->Release(found);
	} else if (self->path_count && SUCCEEDED(raven_association(&IID_IQueryAssociations, (void **)&found))) {
		if (SUCCEEDED(found->lpVtbl->Init(found, self->directory ? 0 : ASSOCF_INIT_DEFAULTTOSTAR, self->directory ? L"Folder" : self->paths, NULL, NULL)))
			found->lpVtbl->GetKey(found, 0, ASSOCKEY_CLASS, NULL, &key);
		found->lpVtbl->Release(found);
	}
	return key;
}

HRESULT WINAPI SHCreateDefaultContextMenu(const DEFCONTEXTMENU *given, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!given || (given->cidl && (!given->apidl || !given->psf)))
		return E_INVALIDARG;
	item_menu *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = (IContextMenuVtbl *)&menu_table;
	self->references = 1;
	self->window = given->hwnd;
	if ((self->folder = given->psf))
		IShellFolder_AddRef(self->folder);
	if ((self->callback = given->pcmcb))
		IContextMenuCB_AddRef(self->callback);
	HRESULT status = collect_paths(self, given->cidl, given->apidl);
	if (SUCCEEDED(status)) {
		if (self->path_count) {
			const DWORD attributes = GetFileAttributesW(self->paths);
			self->directory = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
			IShellFolder_GetUIObjectOf(self->folder, self->window, given->cidl, given->apidl, &IID_IDataObject, NULL, (void **)&self->data);
		}
		self->class = class_of(self, given);
		find_verbs(self);
		status = menu_query(&self->face, iid, out);
	}
	menu_release(&self->face);
	return status;
}

HRESULT raven_items_menu(HWND window, IShellFolder *folder, UINT count, PCUITEMID_CHILD_ARRAY items, REFIID iid, void **out)
{
	const DEFCONTEXTMENU given = {window, NULL, NULL, folder, count, items};
	return SHCreateDefaultContextMenu(&given, iid, out);
}

/* The callback of the older call is a function; this makes it the interface of the newer one. */
typedef struct {
	IContextMenuCB face;
	LONG references;
	LPFNDFMCALLBACK function;
} menu_callback;

static HRESULT WINAPI callback_query(IContextMenuCB *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IContextMenuCB))
		return E_NOINTERFACE;
	*out = face;
	InterlockedIncrement(&((menu_callback *)face)->references);
	return S_OK;
}

static ULONG WINAPI callback_reference(IContextMenuCB *face) { return InterlockedIncrement(&((menu_callback *)face)->references); }

static ULONG WINAPI callback_release(IContextMenuCB *face)
{
	const LONG left = InterlockedDecrement(&((menu_callback *)face)->references);
	if (!left)
		HeapFree(GetProcessHeap(), 0, face);
	return left;
}

static HRESULT WINAPI callback_call(IContextMenuCB *face, IShellFolder *folder, HWND window, IDataObject *data, UINT message, WPARAM wparam, LPARAM lparam)
{
	return ((menu_callback *)face)->function(folder, window, data, message, wparam, lparam);
}

static const IContextMenuCBVtbl callback_table = {callback_query, callback_reference, callback_release, callback_call};

HRESULT WINAPI CDefFolderMenu_Create2(PCIDLIST_ABSOLUTE list, HWND window, UINT count, PCUITEMID_CHILD_ARRAY items, IShellFolder *folder,
	LPFNDFMCALLBACK function, UINT keys, const HKEY *classes, IContextMenu **out)
{
	DEFCONTEXTMENU given = {window, NULL, list, folder, count, items, NULL, keys, classes};
	if (function) {
		menu_callback *const callback = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *callback);
		if (!callback)
			return E_OUTOFMEMORY;
		callback->face.lpVtbl = (IContextMenuCBVtbl *)&callback_table;
		callback->references = 1;
		callback->function = function;
		given.pcmcb = &callback->face;
	}
	const HRESULT status = SHCreateDefaultContextMenu(&given, &IID_IContextMenu, (void **)out);
	if (given.pcmcb)
		IContextMenuCB_Release(given.pcmcb);
	return status;
}
