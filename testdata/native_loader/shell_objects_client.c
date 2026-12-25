/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The objects of the shell and of COM that programs create by class: file operations, collections, jump lists, the progress window, default
 * programs, categories and the desktop's small ones, and the property values they hand around. */
#define _WIN32_WINNT 0x0a00
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <shlwapi.h>
#include <comcat.h>
#include <propidl.h>

static WCHAR folder[MAX_PATH], first[MAX_PATH], second[MAX_PATH], below[MAX_PATH];

/* There is no C library here, and the compiler calls for these. */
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

void *memcpy(void *out, const void *from, size_t size)
{
	unsigned char *at = out;
	for (const unsigned char *source = from; size; --size)
		*at++ = *source++;
	return out;
}

static BOOL there(const WCHAR *path)
{
	return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL write_file(const WCHAR *path)
{
	DWORD written;
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	const BOOL done = file != INVALID_HANDLE_VALUE && WriteFile(file, "shell", 5, &written, NULL);
	CloseHandle(file);
	return done;
}

static void join(WCHAR *out, const WCHAR *base, const WCHAR *name)
{
	lstrcpyW(out, base);
	lstrcatW(out, L"\\");
	lstrcatW(out, name);
}

/* ---- classes ---- */

static int try_classes(void)
{
	static const struct {
		const CLSID *clsid;
		const IID *iid;
	} classes[] = {{&CLSID_FileOperation, &IID_IFileOperation}, {&CLSID_EnumerableObjectCollection, &IID_IObjectCollection},
		{&CLSID_DestinationList, &IID_ICustomDestinationList}, {&CLSID_ApplicationDestinations, &IID_IApplicationDestinations},
		{&CLSID_ApplicationDocumentLists, &IID_IApplicationDocumentLists}, {&CLSID_ProgressDialog, &IID_IProgressDialog},
		{&CLSID_ApplicationAssociationRegistration, &IID_IApplicationAssociationRegistration},
		{&CLSID_ApplicationAssociationRegistrationUI, &IID_IApplicationAssociationRegistrationUI}, {&CLSID_StdComponentCategoriesMgr, &IID_ICatRegister},
		{&CLSID_DragDropHelper, &IID_IDragSourceHelper}, {&CLSID_DragDropHelper, &IID_IDropTargetHelper},
		{&CLSID_VirtualDesktopManager, &IID_IVirtualDesktopManager}, {&CLSID_DesktopWallpaper, &IID_IDesktopWallpaper},
		{&CLSID_OpenControlPanel, &IID_IOpenControlPanel}, {&CLSID_UserNotification, &IID_IUserNotification},
		{&CLSID_UserNotification, &IID_IUserNotification2}, {&CLSID_ShellDesktop, &IID_IShellFolder}, {&CLSID_TaskbarList, &IID_ITaskbarList3},
		{&CLSID_ShellLink, &IID_IShellLinkW}, {&CLSID_KnownFolderManager, &IID_IKnownFolderManager}, {&CLSID_FileOpenDialog, &IID_IFileOpenDialog}};
	for (UINT at = 0; at < ARRAYSIZE(classes); ++at) {
		IUnknown *object = NULL;
		IClassFactory *factory;
		if (CoCreateInstance(classes[at].clsid, NULL, CLSCTX_INPROC_SERVER, classes[at].iid, (void **)&object) || !object)
			return 10 + (int)at;
		IUnknown_Release(object);
		if (CoGetClassObject(classes[at].clsid, CLSCTX_INPROC_SERVER, NULL, &IID_IClassFactory, (void **)&factory))
			return 40 + (int)at;
		if (IClassFactory_CreateInstance(factory, NULL, classes[at].iid, (void **)&object))
			return 70 + (int)at;
		IUnknown_Release(object);
		IClassFactory_Release(factory);
	}
	HRESULT (WINAPI *serve)(REFCLSID, REFIID, void **) = (void *)GetProcAddress(GetModuleHandleW(L"shell32.dll"), "DllGetClassObject");
	IClassFactory *factory;
	WCHAR library[MAX_PATH];
	DWORD size = sizeof library;
	if (!serve || serve(&CLSID_FileOperation, &IID_IClassFactory, (void **)&factory) || serve(&IID_IUnknown, &IID_IClassFactory, (void **)&factory) != CLASS_E_CLASSNOTAVAILABLE)
		return 100;
	return RegGetValueW(HKEY_CLASSES_ROOT, L"CLSID\\{3AD05575-8857-4850-9277-11B85BDB8E09}\\InprocServer32", NULL, RRF_RT_REG_SZ, NULL, library, &size) ? 101 : 0;
}

/* ---- file operations ---- */

static int try_files(void)
{
	IFileOperation *operation;
	IShellItem *source, *target;
	WCHAR path[MAX_PATH];
	WINBOOL aborted = TRUE;
	if (CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_ALL, &IID_IFileOperation, (void **)&operation) || IFileOperation_PerformOperations(operation) != E_UNEXPECTED)
		return 110;
	if (SHCreateItemFromParsingName(first, NULL, &IID_IShellItem, (void **)&source) || SHCreateItemFromParsingName(below, NULL, &IID_IShellItem, (void **)&target))
		return 111;
	IFileOperation_SetOperationFlags(operation, FOF_NO_UI);
	if (IFileOperation_CopyItem(operation, source, target, L"copied.txt", NULL) || IFileOperation_NewItem(operation, target, FILE_ATTRIBUTE_DIRECTORY, L"made", NULL, NULL) ||
		IFileOperation_PerformOperations(operation) || IFileOperation_GetAnyOperationsAborted(operation, &aborted) || aborted)
		return 112;
	join(path, below, L"copied.txt");
	if (!there(path) || !there(first))
		return 113;
	join(path, below, L"made");
	if (!there(path))
		return 114;
	/* What was asked for is done once. */
	if (IFileOperation_PerformOperations(operation) != E_UNEXPECTED || IFileOperation_RenameItem(operation, source, L"renamed.txt", NULL) || IFileOperation_PerformOperations(operation))
		return 115;
	join(path, folder, L"renamed.txt");
	if (!there(path) || there(first))
		return 116;
	IShellItem_Release(source);
	if (SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&source) || IFileOperation_MoveItem(operation, source, target, NULL, NULL) || IFileOperation_PerformOperations(operation) || there(path))
		return 117;
	IShellItem_Release(source);
	if (SHCreateItemFromParsingName(second, NULL, &IID_IShellItem, (void **)&source) || IFileOperation_DeleteItem(operation, source, NULL) || IFileOperation_DeleteItem(operation, target, NULL) ||
		IFileOperation_PerformOperations(operation) || there(second) || there(below))
		return 118;
	IShellItem_Release(source);
	IShellItem_Release(target);
	IFileOperation_Release(operation);
	return 0;
}

/* ---- collections and jump lists ---- */
