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
