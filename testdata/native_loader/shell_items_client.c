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
