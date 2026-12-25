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
