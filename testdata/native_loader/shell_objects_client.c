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

static int try_lists(void)
{
	IObjectCollection *items;
	IObjectArray *removed;
	IEnumObjects *walk;
	ICustomDestinationList *list;
	IUnknown *item;
	UINT count = 9;
	ULONG given;
	if (CoCreateInstance(&CLSID_EnumerableObjectCollection, NULL, CLSCTX_INPROC, &IID_IObjectCollection, (void **)&items))
		return 120;
	if (IObjectCollection_GetCount(items, &count) || count || IObjectCollection_AddObject(items, (IUnknown *)items) != S_OK)
		return 121;
	if (IObjectCollection_GetAt(items, 0, &IID_IObjectArray, (void **)&removed) || IObjectCollection_GetAt(items, 1, &IID_IUnknown, (void **)&item) != E_BOUNDS)
		return 122;
	if (IObjectCollection_QueryInterface(items, &IID_IEnumObjects, (void **)&walk) || IEnumObjects_Next(walk, 1, &IID_IUnknown, (void **)&item, &given) || given != 1 ||
		IEnumObjects_Next(walk, 1, &IID_IUnknown, (void **)&item, &given) != S_FALSE || given)
		return 123;
	if (IObjectCollection_RemoveObjectAt(items, 0) || IObjectCollection_RemoveObjectAt(items, 0) != E_BOUNDS)
		return 124;
	if (CoCreateInstance(&CLSID_DestinationList, NULL, CLSCTX_INPROC, &IID_ICustomDestinationList, (void **)&list) || ICustomDestinationList_SetAppID(list, L"Raven.Test") ||
		ICustomDestinationList_BeginList(list, &count, &IID_IObjectArray, (void **)&removed) || !count || IObjectArray_GetCount(removed, &count) || count)
		return 125;
	return ICustomDestinationList_AddUserTasks(list, (IObjectArray *)items) || ICustomDestinationList_CommitList(list) ? 126 : 0;
}

/* ---- the progress window ---- */

/* The header leaves the methods of IUnknown out of this interface's table. */
#define METHODS(dialog) ((const IProgressDialogVtbl *)((void **)(dialog)->lpVtbl + 3))

static int try_progress(void)
{
	IProgressDialog *dialog;
	IOleWindow *place;
	HWND window;
	WCHAR title[32];
	if (CoCreateInstance(&CLSID_ProgressDialog, NULL, CLSCTX_INPROC, &IID_IProgressDialog, (void **)&dialog) || METHODS(dialog)->SetTitle(dialog, L"Raven at work") ||
		METHODS(dialog)->StartProgressDialog(dialog, NULL, NULL, PROGDLG_NORMAL | PROGDLG_AUTOTIME, NULL) || METHODS(dialog)->SetLine(dialog, 1, L"one", FALSE, NULL) ||
		METHODS(dialog)->SetProgress(dialog, 30, 100) || METHODS(dialog)->HasUserCancelled(dialog))
		return 130;
	if (IUnknown_QueryInterface((IUnknown *)dialog, &IID_IOleWindow, (void **)&place) || IOleWindow_GetWindow(place, &window) || !IsWindowVisible(window))
		return 131;
	if (!SendMessageW(window, WM_GETTEXT, ARRAYSIZE(title), (LPARAM)title) || lstrcmpW(title, L"Raven at work"))
		return 132;
	SendMessageW(window, WM_CLOSE, 0, 0);
	if (!METHODS(dialog)->HasUserCancelled(dialog) || METHODS(dialog)->StopProgressDialog(dialog) || IsWindow(window))
		return 133;
	IOleWindow_Release(place);
	IUnknown_Release((IUnknown *)dialog);
	return 0;
}

/* ---- default programs ---- */

static void set_text(HKEY root, const WCHAR *key, const WCHAR *name, const WCHAR *value)
{
	RegSetKeyValueW(root, key, name, REG_SZ, value, ((DWORD)lstrlenW(value) + 1) * sizeof(WCHAR));
}

static int try_defaults(void)
{
	IApplicationAssociationRegistration *defaults;
	WCHAR *found;
	WINBOOL chosen = TRUE;
	set_text(HKEY_CURRENT_USER, L"Software\\Classes\\.ravenfirst", NULL, L"Raven.First");
	set_text(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", L"Raven Second", L"Software\\RavenSecond\\Capabilities");
	set_text(HKEY_CURRENT_USER, L"Software\\RavenSecond\\Capabilities\\FileAssociations", L".ravenfirst", L"Raven.Second");
	if (CoCreateInstance(&CLSID_ApplicationAssociationRegistration, NULL, CLSCTX_INPROC, &IID_IApplicationAssociationRegistration, (void **)&defaults) ||
		IApplicationAssociationRegistration_QueryCurrentDefault(defaults, L".ravenfirst", AT_FILEEXTENSION, AL_EFFECTIVE, &found) || lstrcmpW(found, L"Raven.First"))
		return 140;
	CoTaskMemFree(found);
	if (IApplicationAssociationRegistration_QueryCurrentDefault(defaults, L"ravenfirst", AT_FILEEXTENSION, AL_EFFECTIVE, &found) != E_INVALIDARG ||
		IApplicationAssociationRegistration_QueryAppIsDefault(defaults, L".ravenfirst", AT_FILEEXTENSION, AL_EFFECTIVE, L"Raven Second", &chosen) || chosen)
		return 141;
	if (IApplicationAssociationRegistration_SetAppAsDefaultAll(defaults, L"Raven Second") ||
		IApplicationAssociationRegistration_QueryAppIsDefaultAll(defaults, AL_EFFECTIVE, L"Raven Second", &chosen) || !chosen)
		return 142;
	if (IApplicationAssociationRegistration_QueryCurrentDefault(defaults, L".ravenfirst", AT_FILEEXTENSION, AL_USER, &found) || lstrcmpW(found, L"Raven.Second"))
		return 143;
	return 0;
}

/* ---- categories ---- */

static const CATID category = {0x178fc163, 0xf585, 0x4e24, {0x9c, 0x13, 0x4b, 0xb7, 0xfa, 0xf8, 0x01, 0x46}};
static const CLSID member = {0x178fc164, 0xf585, 0x4e24, {0x9c, 0x13, 0x4b, 0xb7, 0xfa, 0xf8, 0x01, 0x46}};

static int try_categories(void)
{
	ICatRegister *registrar;
	ICatInformation *information;
	IEnumGUID *classes;
	CATEGORYINFO info = {category, 0x409, L"Raven things"};
	CATID wanted = category;
	CLSID found;
	WCHAR *text;
	ULONG given;
	if (CoCreateInstance(&CLSID_StdComponentCategoriesMgr, NULL, CLSCTX_INPROC, &IID_ICatRegister, (void **)&registrar) ||
		ICatRegister_QueryInterface(registrar, &IID_ICatInformation, (void **)&information))
		return 150;
	if (ICatInformation_GetCategoryDesc(information, &category, 0x409, &text) != CAT_E_CATIDNOEXIST || ICatRegister_RegisterCategories(registrar, 1, &info) ||
		ICatInformation_GetCategoryDesc(information, &category, 0x410, &text) || lstrcmpW(text, L"Raven things"))
		return 151;
	if (ICatInformation_IsClassOfCategories(information, &member, 1, &wanted, ~0U, NULL) != S_FALSE || ICatRegister_RegisterClassImplCategories(registrar, &member, 1, &wanted) ||
		ICatInformation_IsClassOfCategories(information, &member, 1, &wanted, ~0U, NULL))
		return 152;
	if (ICatInformation_EnumClassesOfCategories(information, 1, &wanted, ~0U, NULL, &classes) || IEnumGUID_Next(classes, 1, &found, &given) || !IsEqualCLSID(&found, &member) ||
		IEnumGUID_Next(classes, 1, &found, &given) != S_FALSE)
		return 153;
	return ICatRegister_UnRegisterClassImplCategories(registrar, &member, 1, &wanted) || ICatInformation_IsClassOfCategories(information, &member, 1, &wanted, ~0U, NULL) != S_FALSE ||
		ICatRegister_UnRegisterCategories(registrar, 1, &wanted) || ICatInformation_GetCategoryDesc(information, &category, 0x409, &text) != CAT_E_CATIDNOEXIST ? 154 : 0;
}

/* ---- the desktop ---- */

static int try_desktop(void)
{
	IVirtualDesktopManager *desktops;
	IDesktopWallpaper *wallpaper;
	const HWND window = CreateWindowExW(0, L"Static", L"", WS_OVERLAPPED, 0, 0, 50, 50, NULL, NULL, NULL, NULL);
	WINBOOL current = FALSE;
	GUID desktop;
	WCHAR *monitor;
	RECT place;
	UINT count = 0;
	if (CoCreateInstance(&CLSID_VirtualDesktopManager, NULL, CLSCTX_INPROC, &IID_IVirtualDesktopManager, (void **)&desktops) ||
		IVirtualDesktopManager_IsWindowOnCurrentVirtualDesktop(desktops, window, &current) || !current || IVirtualDesktopManager_GetWindowDesktopId(desktops, window, &desktop) ||
		IsEqualGUID(&desktop, &GUID_NULL) || IVirtualDesktopManager_MoveWindowToDesktop(desktops, window, &desktop))
		return 160;
	if (CoCreateInstance(&CLSID_DesktopWallpaper, NULL, CLSCTX_ALL, &IID_IDesktopWallpaper, (void **)&wallpaper) ||
		IDesktopWallpaper_GetMonitorDevicePathCount(wallpaper, &count) || !count || IDesktopWallpaper_GetMonitorDevicePathAt(wallpaper, 0, &monitor) ||
		IDesktopWallpaper_GetMonitorRECT(wallpaper, monitor, &place) || place.right <= place.left)
		return 161;
	return 0;
}

/* ---- property values ---- */

/* The memory for values is an object of C++, whose methods take it in a register where programs are 32 bits wide. */
#ifdef __i386__
#define METHOD __attribute__((thiscall))
#else
#define METHOD
#endif

static void *METHOD give(void *self, ULONG size) { return CoTaskMemAlloc(size); }
static void METHOD take(void *self, void *memory) { CoTaskMemFree(memory); }

BOOLEAN WINAPI StgConvertPropertyToVariant(const SERIALIZEDPROPERTYVALUE *property, USHORT page, PROPVARIANT *value, void *memory);

static int try_values(void)
{
	PROPVARIANT value = {0}, copy = {0}, back = {0};
	void *const methods[] = {(void *)give, (void *)take}, *const memory = (void *)methods;
	SERIALIZEDPROPERTYVALUE *stored;
	ULONG size = 0;
	value.vt = VT_VECTOR | VT_LPWSTR;
	value.calpwstr.cElems = 2;
	value.calpwstr.pElems = CoTaskMemAlloc(2 * sizeof(WCHAR *));
	SHStrDupW(L"one", &value.calpwstr.pElems[0]);
	SHStrDupW(L"second", &value.calpwstr.pElems[1]);
	if (PropVariantCopy(&copy, &value) || copy.calpwstr.pElems == value.calpwstr.pElems || lstrcmpW(copy.calpwstr.pElems[1], L"second"))
		return 170;
	StgConvertVariantToProperty(&value, CP_WINUNICODE, NULL, &size, 2, FALSE, NULL);
	/* The kind, the count, and two texts with their lengths, each filled to four bytes. */
	if (size != 4 + 4 + 4 + 8 + 4 + 16)
		return 171;
	stored = CoTaskMemAlloc(size);
	if (!StgConvertVariantToProperty(&value, CP_WINUNICODE, stored, &size, 2, FALSE, NULL) || stored->dwType != (VT_VECTOR | VT_LPWSTR))
		return 172;
	StgConvertPropertyToVariant(stored, CP_WINUNICODE, &back, (void *)&memory);
	if (back.vt != value.vt || back.calpwstr.cElems != 2 || lstrcmpW(back.calpwstr.pElems[0], L"one"))
		return 173;
	if (PropVariantClear(&value) || value.vt || PropVariantClear(&copy) || copy.vt)
		return 174;
	value.vt = 0x7ff;
	return PropVariantClear(&value) == STG_E_INVALIDPARAMETER ? 0 : 175;
}

/* ---- the table of running objects ---- */

static int try_running(void)
{
	IRunningObjectTable *table;
	IMoniker *moniker, *same;
	IUnknown *found;
	DWORD cookie;
	if (GetRunningObjectTable(0, &table) || CreateFileMoniker(L"C:\\raven\\Running.txt", &moniker) || CreateFileMoniker(L"C:\\RAVEN\\running.txt", &same))
		return 180;
	if (IRunningObjectTable_Register(table, 0x80, (IUnknown *)moniker, moniker, &cookie) != E_INVALIDARG ||
		IRunningObjectTable_Register(table, ROTFLAGS_REGISTRATIONKEEPSALIVE, (IUnknown *)table, moniker, &cookie))
		return 181;
	if (IRunningObjectTable_IsRunning(table, same) || IRunningObjectTable_GetObject(table, same, &found) || IUnknown_Release(found) == 0)
		return 182;
	if (IRunningObjectTable_Revoke(table, cookie) || IRunningObjectTable_IsRunning(table, same) != S_FALSE || IRunningObjectTable_GetObject(table, same, &found) != MK_E_UNAVAILABLE)
		return 183;
	return 0;
}

int raven_entry(void)
{
	int failed;
	CoInitialize(NULL);
	GetTempPathW(MAX_PATH, folder);
	lstrcatW(folder, L"raven-shell-objects");
	CreateDirectoryW(folder, NULL);
	join(first, folder, L"first.txt");
	join(second, folder, L"second.txt");
	join(below, folder, L"below");
	CreateDirectoryW(below, NULL);
	if (!write_file(first) || !write_file(second))
		return 1;
	if ((failed = try_classes()) || (failed = try_files()) || (failed = try_lists()) || (failed = try_progress()) || (failed = try_defaults()) || (failed = try_categories()) ||
		(failed = try_desktop()) || (failed = try_values()) || (failed = try_running()))
		return failed;
	CoUninitialize();
	return 0;
}
