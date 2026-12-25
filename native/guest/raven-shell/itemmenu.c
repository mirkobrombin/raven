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
