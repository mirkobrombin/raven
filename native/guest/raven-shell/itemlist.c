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

BOOL raven_path_of_list(PCIDLIST_ABSOLUTE list, WCHAR *path)
{
	BOOL (WINAPI *path_of)(PCIDLIST_ABSOLUTE, LPWSTR) = raven_system_call("SHGetPathFromIDListW");
	return path_of && path_of(list, path);
}

/* Lists ------------------------------------------------------------------------------------------------------ */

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

/* The items of the child's list after those that lead to the parent. */
PUIDLIST_RELATIVE WINAPI ILFindChild(PIDLIST_ABSOLUTE parent, PCIDLIST_ABSOLUTE child)
{
	PCUIDLIST_RELATIVE at = (PCUIDLIST_RELATIVE)child;
	WCHAR folder[MAX_PATH], path[MAX_PATH] = L"";
	if (!parent || !child || !raven_list_path(L"", (PCUIDLIST_RELATIVE)parent, folder, MAX_PATH))
		return NULL;
	while (lstrcmpiW(folder, path)) {
		PITEMID_CHILD item;
		BOOL known;
		if (!at->mkid.cb || !(item = ILCloneFirst(at)))
			return NULL;
		known = raven_list_path(path, (PCUIDLIST_RELATIVE)item, path, MAX_PATH);
		ILFree((PIDLIST_RELATIVE)item);
		if (!known)
			return NULL;
		at = (PCUIDLIST_RELATIVE)((const BYTE *)at + at->mkid.cb);
	}
	return (PUIDLIST_RELATIVE)at;
}

BOOL WINAPI SHGetPathFromIDListA(PCIDLIST_ABSOLUTE list, LPSTR out)
{
	WCHAR path[MAX_PATH];
	if (out)
		*out = 0;
	return out && list && raven_path_of_list(list, path) && WideCharToMultiByte(CP_ACP, 0, path, -1, out, MAX_PATH, NULL, NULL);
}

HRESULT WINAPI SHGetFolderLocation(HWND window, int folder, HANDLE token, DWORD reserved, PIDLIST_ABSOLUTE *out)
{
	HRESULT (WINAPI *location)(HWND, int, PIDLIST_ABSOLUTE *) = raven_system_call("SHGetSpecialFolderLocation");
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return location ? location(window, folder, out) : E_FAIL;
}

HRESULT WINAPI SHGetNameFromIDList(PCIDLIST_ABSOLUTE list, SIGDN kind, PWSTR *out)
{
	IShellItem *item;
	HRESULT result;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	result = SHCreateItemFromIDList(list, &IID_IShellItem, (void **)&item);
	if (FAILED(result))
		return result;
	result = IShellItem_GetDisplayName(item, kind, out);
	IShellItem_Release(item);
	return result;
}

/* The list of an object that knows its own place: a folder, an item or a data object of one file. */
HRESULT WINAPI SHGetIDListFromObject(IUnknown *object, PIDLIST_ABSOLUTE *out)
{
	IPersistFolder2 *folder;
	IDataObject *data;
	IShellItem *item;
	WCHAR path[MAX_PATH];
	HRESULT result;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!object)
		return E_NOINTERFACE;
	if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IPersistFolder2, (void **)&folder))) {
		result = IPersistFolder2_GetCurFolder(folder, out);
		IPersistFolder2_Release(folder);
		return result;
	}
	result = IUnknown_QueryInterface(object, &IID_IShellItem, (void **)&item);
	if (FAILED(result) && SUCCEEDED(IUnknown_QueryInterface(object, &IID_IDataObject, (void **)&data))) {
		result = SHGetItemFromDataObject(data, DOGIF_ONLY_IF_ONE, &IID_IShellItem, (void **)&item);
		IDataObject_Release(data);
	}
	if (FAILED(result))
		return E_NOINTERFACE;
	result = raven_item_path(item, path);
	IShellItem_Release(item);
	if (FAILED(result))
		return result;
	*out = SHSimpleIDListFromPath(path);
	return *out ? S_OK : E_OUTOFMEMORY;
}

/* Items ------------------------------------------------------------------------------------------------------ */

HRESULT WINAPI SHCreateItemWithParent(PCIDLIST_ABSOLUTE parent, IShellFolder *folder, PCUITEMID_CHILD child, REFIID iid, void **out)
{
	HRESULT (WINAPI *create)(PCIDLIST_ABSOLUTE, IShellFolder *, PCUITEMID_CHILD, IShellItem **) = SHCreateShellItem;
	IShellItem *item;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	result = create(parent, folder, child, &item);
	if (FAILED(result))
		return result;
	result = IShellItem_QueryInterface(item, iid, out);
	IShellItem_Release(item);
	return result;
}

HRESULT WINAPI SHCreateItemFromRelativeName(IShellItem *parent, PCWSTR name, IBindCtx *context, REFIID iid, void **out)
{
	WCHAR path[MAX_PATH];
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!parent || !name)
		return E_INVALIDARG;
	result = raven_item_path(parent, path);
	if (FAILED(result))
		return result;
	join_path(path, MAX_PATH, path, name);
	return raven_item_from_path(path, iid, out);
}

/* The item of a known folder, or one below it by its name. */
HRESULT WINAPI SHCreateItemInKnownFolder(REFKNOWNFOLDERID folder, DWORD flags, PCWSTR name, REFIID iid, void **out)
{
	HRESULT (WINAPI *path_of)(REFKNOWNFOLDERID, DWORD, HANDLE, PWSTR *) = raven_system_call("SHGetKnownFolderPath");
	WCHAR path[MAX_PATH];
	PWSTR found = NULL;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	result = path_of ? path_of(folder, flags, NULL, &found) : E_FAIL;
	if (FAILED(result))
		return result;
	copy_text(path, MAX_PATH, found);
	CoTaskMemFree(found);
	if (name)
		join_path(path, MAX_PATH, path, name);
	return raven_item_from_path(path, iid, out);
}

HRESULT WINAPI SHGetKnownFolderItem(REFKNOWNFOLDERID folder, KNOWN_FOLDER_FLAG flags, HANDLE token, REFIID iid, void **out)
{
	return SHCreateItemInKnownFolder(folder, flags, NULL, iid, out);
}

HRESULT WINAPI SHGetItemFromDataObject(IDataObject *object, DATAOBJ_GET_ITEM_FLAGS flags, REFIID iid, void **out)
{
	IShellItemArray *items;
	IShellItem *item;
	DWORD count = 0;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	result = SHCreateShellItemArrayFromDataObject(object, &IID_IShellItemArray, (void **)&items);
	if (FAILED(result))
		return result;
	IShellItemArray_GetCount(items, &count);
	result = flags & DOGIF_ONLY_IF_ONE && count != 1 ? E_FAIL : IShellItemArray_GetItemAt(items, 0, &item);
	IShellItemArray_Release(items);
	if (FAILED(result))
		return result;
	result = IShellItem_QueryInterface(item, iid, out);
	IShellItem_Release(item);
	return result;
}

HRESULT WINAPI SHGetItemFromObject(IUnknown *object, REFIID iid, void **out)
{
	PIDLIST_ABSOLUTE list;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	result = SHGetIDListFromObject(object, &list);
	if (FAILED(result))
		return result;
	result = SHCreateItemFromIDList(list, iid, out);
	ILFree((PIDLIST_RELATIVE)list);
	return result;
}

HRESULT WINAPI SHBindToObject(IShellFolder *folder, PCUIDLIST_RELATIVE list, IBindCtx *context, REFIID iid, void **out)
{
	IShellFolder *from = folder;
	HRESULT result = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!from)
		result = SHGetDesktopFolder(&from);
	if (FAILED(result))
		return result;
	result = list && list->mkid.cb ? IShellFolder_BindToObject(from, list, context, iid, out) : IShellFolder_QueryInterface(from, iid, out);
	if (!folder)
		IShellFolder_Release(from);
	return result;
}

HRESULT WINAPI SHCLSIDFromString(PCWSTR text, CLSID *out) { return CLSIDFromString(text, out); }
LPVOID WINAPI SHAlloc(SIZE_T size) { return CoTaskMemAlloc(size); }
void WINAPI SHFree(LPVOID block) { CoTaskMemFree(block); }
