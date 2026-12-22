/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Shell items made from lists, folders and data objects, the lists taken apart, the files a data object carries, and the recycle bin. */
#define _WIN32_WINNT 0x0601
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <commoncontrols.h>

static WCHAR folder[MAX_PATH], first[MAX_PATH], second[MAX_PATH], text[MAX_PATH];
static const GUID image_list = {0x46eb5926, 0x582e, 0x4017, {0x9f, 0xdf, 0xe8, 0x99, 0x8d, 0xaa, 0x09, 0x50}};
static PIDLIST_ABSOLUTE place;
static ITEMIDLIST *children[2];

/* There is no C library here, and the compiler calls for these two. */
int memcmp(const void *left, const void *right, size_t size)
{
	const unsigned char *a = left, *b = right;
	for (; size; --size, ++a, ++b)
		if (*a != *b)
			return *a - *b;
	return 0;
}

void *memset(void *out, int value, size_t size)
{
	for (unsigned char *at = out; size; --size)
		*at++ = (unsigned char)value;
	return out;
}

static BOOL write_file(const WCHAR *path)
{
	DWORD written;
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	const BOOL done = file != INVALID_HANDLE_VALUE && WriteFile(file, "shell", 5, &written, NULL);
	CloseHandle(file);
	return done;
}

static BOOL item_is(IShellItem *item, const WCHAR *path)
{
	LPWSTR name = NULL;
	const BOOL same = SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &name)) && !lstrcmpiW(name, path);
	CoTaskMemFree(name);
	return same;
}

static int try_lists(void)
{
	PIDLIST_ABSOLUTE whole = ILCombine(place, children[0]), copy, parent;
	PWSTR name;
	char narrow[MAX_PATH];
	CLSID class;
	if (!SHGetPathFromIDListA(whole, narrow) || !MultiByteToWideChar(CP_ACP, 0, narrow, -1, text, MAX_PATH) || lstrcmpiW(text, first))
		return 10;
	if (!ILIsParent(place, whole, TRUE) || ILIsParent(whole, place, FALSE) || ILFindChild(place, whole) == NULL || ILGetSize(ILFindChild(place, whole)) != ILGetSize(children[0]))
		return 11;
	if (SHGetNameFromIDList(whole, SIGDN_PARENTRELATIVE, &name) || lstrcmpiW(name, L"first.txt"))
		return 12;
	CoTaskMemFree(name);
	copy = ILCloneFull(whole);
	if (!ILRemoveLastID(copy) || !ILIsEqual(copy, place))
		return 13;
	/* A list made of a path in one item loses its last name. */
	parent = SHSimpleIDListFromPath(first);
	if (!ILRemoveLastID(parent) || !SHGetPathFromIDListW(parent, text) || lstrcmpiW(text, folder))
		return 14;
	copy = ILAppendID(copy, &children[1]->mkid, TRUE);
	if (!SHGetPathFromIDListW(copy, text) || lstrcmpiW(text, second))
		return 15;
	ILFree(parent);
	ILFree(copy);
	ILFree(whole);
	if (SHGetFolderLocation(NULL, CSIDL_PERSONAL, NULL, 0, &whole) || !SHGetPathFromIDListW(whole, text) || !text[0])
		return 16;
	ILFree(whole);
	return SHCLSIDFromString(L"{000214E6-0000-0000-C000-000000000046}", &class) || !IsEqualGUID(&class, &IID_IShellFolder) ? 17 : 0;
}

static int try_items(void)
{
	IShellItem *item, *parent;
	IShellItemArray *items;
	IEnumShellItems *walk;
	IShellFolder *bound;
	IStream *stream;
	PIDLIST_ABSOLUTE list;
	SFGAOF attributes;
	DWORD count;
	ULONG given;
	char bytes[8];
	if (SHCreateItemWithParent(place, NULL, children[0], &IID_IShellItem, (void **)&item) || !item_is(item, first) || IShellItem_GetParent(item, &parent))
		return 20;
	if (IShellItem_BindToHandler(item, NULL, &BHID_Stream, &IID_IStream, (void **)&stream) || FAILED(IStream_Read(stream, bytes, 8, &given)) || given != 5 || bytes[0] != 's')
		return 21;
	IStream_Release(stream);
	IShellItem_Release(item);
	/* The folder object knows its own list, so a child of it is enough. */
	if (IShellItem_BindToHandler(parent, NULL, &BHID_SFObject, &IID_IShellFolder, (void **)&bound) || SHGetIDListFromObject((IUnknown *)bound, &list) || !ILIsEqual(list, place))
		return 22;
	ILFree(list);
	if (SHCreateItemWithParent(NULL, bound, children[1], &IID_IShellItem, (void **)&item) || !item_is(item, second))
		return 23;
	IShellFolder_Release(bound);
	IShellItem_Release(item);
	if (SHCreateItemFromRelativeName(parent, L"second.txt", NULL, &IID_IShellItem, (void **)&item) || SHGetIDListFromObject((IUnknown *)item, &list) || !SHGetPathFromIDListW(list, text) ||
		lstrcmpiW(text, second))
		return 24;
	if (SHCreateShellItemArrayFromIDLists(1, (PCIDLIST_ABSOLUTE_ARRAY)&list, &items) || IShellItemArray_GetCount(items, &count) || count != 1)
		return 25;
	IShellItemArray_Release(items);
	IShellItem_Release(item);
	ILFree(list);
	if (SHCreateShellItemArray(place, NULL, 2, (PCUITEMID_CHILD_ARRAY)children, &items) || IShellItemArray_GetAttributes(items, SIATTRIBFLAGS_AND, SFGAO_FILESYSTEM | SFGAO_FOLDER, &attributes) != S_FALSE ||
		attributes != SFGAO_FILESYSTEM)
		return 26;
	if (IShellItemArray_EnumItems(items, &walk) || IEnumShellItems_Skip(walk, 1) || IEnumShellItems_Next(walk, 1, &item, &given) || !item_is(item, second) || IEnumShellItems_Next(walk, 1, &item, &given) != S_FALSE)
		return 27;
	IEnumShellItems_Release(walk);
	IShellItemArray_Release(items);
	if (IShellItem_BindToHandler(parent, NULL, &BHID_EnumItems, &IID_IEnumShellItems, (void **)&walk))
		return 28;
	for (count = 0; IEnumShellItems_Next(walk, 1, &item, &given) == S_OK; ++count)
		IShellItem_Release(item);
	IEnumShellItems_Release(walk);
	IShellItem_Release(parent);
	if (count != 2)
		return 29;
	if (SHGetKnownFolderItem(&FOLDERID_Windows, KF_FLAG_DEFAULT, NULL, &IID_IShellItem, (void **)&item) || !item_is(item, L"C:\\Windows"))
		return 30;
	IShellItem_Release(item);
	return 0;
}

static int try_files(void)
{
	FORMATETC format = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}, listed;
	IEnumFORMATETC *formats;
	IShellItemArray *items;
	IDataObject *data;
	STGMEDIUM medium;
	const CIDA *lists;
	DWORD count = 0, *effect;
	char narrow[8];
	if (SHCreateDataObject(place, 2, (PCUITEMID_CHILD_ARRAY)children, NULL, &IID_IDataObject, (void **)&data) || IDataObject_QueryGetData(data, &format) || IDataObject_GetData(data, &format, &medium))
		return 40;
	if (DragQueryFileW(medium.hGlobal, 0xffffffff, NULL, 0) != 2 || DragQueryFileW(medium.hGlobal, 1, NULL, 0) != (UINT)lstrlenW(second) || DragQueryFileW(medium.hGlobal, 1, text, MAX_PATH) != (UINT)lstrlenW(second) ||
		lstrcmpW(text, second) || DragQueryFileW(medium.hGlobal, 2, text, MAX_PATH) || DragQueryFileA(medium.hGlobal, 0, narrow, 4) != 3 || narrow[1] != ':' || narrow[3])
		return 41;
	DragFinish(medium.hGlobal);
	format.cfFormat = RegisterClipboardFormatW(L"Shell IDList Array");
	if (IDataObject_GetData(data, &format, &medium) || !(lists = GlobalLock(medium.hGlobal)) || lists->cidl != 2 ||
		!SHGetPathFromIDListW((PCIDLIST_ABSOLUTE)((const BYTE *)lists + lists->aoffset[2]), text) || lstrcmpiW(text, second))
		return 42;
	GlobalUnlock(medium.hGlobal);
	ReleaseStgMedium(&medium);
	/* What a program puts there comes back, as its own copy. */
	format.cfFormat = RegisterClipboardFormatW(L"Preferred DropEffect");
	if (IDataObject_GetData(data, &format, &medium) != DV_E_FORMATETC)
		return 43;
	medium.tymed = TYMED_HGLOBAL;
	medium.pUnkForRelease = NULL;
	medium.hGlobal = GlobalAlloc(GMEM_MOVEABLE, 4);
	effect = GlobalLock(medium.hGlobal);
	*effect = DROPEFFECT_MOVE;
	GlobalUnlock(medium.hGlobal);
	if (IDataObject_SetData(data, &format, &medium, TRUE) || IDataObject_GetData(data, &format, &medium) || !(effect = GlobalLock(medium.hGlobal)) || *effect != DROPEFFECT_MOVE)
		return 44;
	GlobalUnlock(medium.hGlobal);
	ReleaseStgMedium(&medium);
	if (IDataObject_EnumFormatEtc(data, DATADIR_GET, &formats))
		return 45;
	while (IEnumFORMATETC_Next(formats, 1, &listed, NULL) == S_OK)
		++count;
	IEnumFORMATETC_Release(formats);
	if (count != 5 || SHCreateShellItemArrayFromDataObject(data, &IID_IShellItemArray, (void **)&items) || IShellItemArray_GetCount(items, &count) || count != 2)
		return 46;
	IShellItemArray_Release(items);
	return IDataObject_Release(data) ? 47 : 0;
}

static int try_opening(void)
{
	static const WCHAR command[] = L"\"C:\\Windows\\System32\\cmd.exe\" /c \"%1\"";
	SHQUERYRBINFO info = {sizeof info};
	SHFILEOPSTRUCTW operation = {NULL, FO_DELETE, folder, NULL, FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT};
	IImageList *pictures;
	int amount = 0;
	if (FindExecutableW(L"no-such-file.raven-shell", NULL, text) != (HINSTANCE)SE_ERR_FNF || FindExecutableW(first, NULL, text) == (HINSTANCE)SE_ERR_FNF)
		return 50;
	lstrcpyW(text, folder);
	lstrcatW(text, L"\\opened.raven-shell");
	if (!write_file(text) || FindExecutableW(text, NULL, second) != (HINSTANCE)SE_ERR_NOASSOC)
		return 51;
	RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Classes\\.raven-shell", NULL, REG_SZ, L"RavenShellTest", 30);
	RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Classes\\RavenShellTest\\shell\\open\\command", NULL, REG_SZ, command, sizeof command);
	if ((INT_PTR)FindExecutableW(text, NULL, second) <= 32 || lstrcmpiW(second, L"C:\\Windows\\System32\\cmd.exe"))
		return 52;
	if (SHGetImageList(SHIL_SMALL, &image_list, (void **)&pictures) || IImageList_GetImageCount(pictures, &amount) || !amount)
		return 53;
	IImageList_Release(pictures);
	if (SHEmptyRecycleBinW(NULL, NULL, SHERB_NOCONFIRMATION) != E_UNEXPECTED)
		return 54;
	/* The whole folder with its three files of five bytes counts as one item. */
	if (SHFileOperationW(&operation) || SHQueryRecycleBinW(L"C:\\", &info) || info.i64NumItems != 1 || info.i64Size != 15)
		return 55;
	/* Another folder of the same name lies beside the first. */
	if (!CreateDirectoryW(folder, NULL) || !write_file(first) || SHFileOperationW(&operation) || SHQueryRecycleBinW(NULL, &info) || info.i64NumItems != 2 || info.i64Size != 20)
		return 57;
	if (SHEmptyRecycleBinW(NULL, NULL, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND) || SHQueryRecycleBinW(NULL, &info) || info.i64NumItems || info.i64Size)
		return 56;
	return 0;
}

int raven_entry(void)
{
	int failed;
	CoInitialize(NULL);
	GetTempPathW(MAX_PATH, folder);
	lstrcatW(folder, L"raven-shell-items");
	CreateDirectoryW(folder, NULL);
	lstrcpyW(first, folder);
	lstrcatW(first, L"\\first.txt");
	lstrcpyW(second, folder);
	lstrcatW(second, L"\\second.txt");
	if (!write_file(first) || !write_file(second) || !(place = SHSimpleIDListFromPath(folder)))
		return 1;
	children[0] = (ITEMIDLIST *)SHSimpleIDListFromPath(L"first.txt");
	children[1] = (ITEMIDLIST *)SHSimpleIDListFromPath(L"second.txt");
	if ((failed = try_lists()) || (failed = try_items()) || (failed = try_files()) || (failed = try_opening()))
		return failed;
	return 0;
}
