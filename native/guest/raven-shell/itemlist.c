/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the calls that lead from item id lists, known folders and objects to shell items, and back. */
#include "items.h"

void *raven_system_call(const char *name)
{
	static HMODULE shell;
	if (!shell)
		shell = LoadLibraryW(L"shell32.dll");
	return shell ? (void *)GetProcAddress(shell, name) : NULL;
}

/* Lists ------------------------------------------------------------------------------------------------------ */

PIDLIST_ABSOLUTE WINAPI SHSimpleIDListFromPath(PCWSTR path)
{
	return ILCreateFromPathW(path);
}

/* Takes the last item off. A list of one item names a whole path, which loses its last name instead. */
BOOL WINAPI ILRemoveLastID(PUIDLIST_RELATIVE list)
{
	WCHAR path[MAX_PATH];
	ITEMIDLIST *last;
	UINT length;
	if (!list || !list->mkid.cb)
		return FALSE;
	last = (ITEMIDLIST *)ILFindLastID(list);
	if ((void *)last == (void *)list && raven_list_path(L"", list, path, MAX_PATH) && is_absolute(path)) {
		length = lstrlenW(path);
		parent_directory(path);
		if (path[0] && lstrlenW(path) < length) {
			last->mkid.cb = (USHORT)(4 + lstrlenW(path) * sizeof(WCHAR));
			last = (ITEMIDLIST *)((BYTE *)last + last->mkid.cb);
		}
	}
	last->mkid.cb = 0;
	return TRUE;
}

/* Joins one item to the end or the start of a list, which is replaced. */
PIDLIST_RELATIVE WINAPI ILAppendID(PIDLIST_RELATIVE list, LPCSHITEMID item, BOOL at_end)
{
	PIDLIST_RELATIVE single = (PIDLIST_RELATIVE)ILCloneFirst((PCUIDLIST_RELATIVE)item), joined;
	if (!list || !single)
		return single;
	joined = (PIDLIST_RELATIVE)ILCombine((PCIDLIST_ABSOLUTE)(at_end ? list : single), (PCUIDLIST_RELATIVE)(at_end ? single : list));
	ILFree(single);
	ILFree(list);
	return joined;
}

/* What a path has after a folder: nothing when it is not below it. */
static const WCHAR *below(const WCHAR *folder, const WCHAR *path)
{
	int length = lstrlenW(folder);
	if (!length)
		return path;
	if (CompareStringOrdinal(folder, length, path, min(length, lstrlenW(path)), TRUE) != CSTR_EQUAL)
		return NULL;
	if (folder[length - 1] == L'\\')
		return path[length] ? path + length : NULL;
	return path[length] == L'\\' && path[length + 1] ? path + length + 1 : NULL;
}

BOOL WINAPI ILIsParent(PCIDLIST_ABSOLUTE parent, PCIDLIST_ABSOLUTE child, BOOL immediate)
{
	WCHAR folder[MAX_PATH], path[MAX_PATH];
	const WCHAR *rest;
	if (!parent || !child || !raven_list_path(L"", (PCUIDLIST_RELATIVE)parent, folder, MAX_PATH) || !raven_list_path(L"", (PCUIDLIST_RELATIVE)child, path, MAX_PATH))
		return FALSE;
	if (!lstrcmpiW(folder, path))
		return !immediate;
	rest = below(folder, path);
	while (rest && immediate && *rest)
		if (*rest++ == L'\\')
			return FALSE;
	return rest != NULL;
}
