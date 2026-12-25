/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Parts of the shell programs take from shell32.dll: names of files and links, menus put together, pages of other programs and settings. */
#define COBJMACROS
#include <windows.h>
#include <prsht.h>
#include <shlobj.h>
#include <shlwapi.h>
#include "measured_lines.h"
#include "shell_parts_answers.inc"

static HMODULE shell;
static WCHAR folder[MAX_PATH];

static void *call(const char *name)
{
	void *found = (void *)GetProcAddress(shell, name);
	if (!found)
		note("%s is missing\n", name);
	return found;
}

/* The end of a path after the folder of the test. */
static const WCHAR *after(const WCHAR *path)
{
	const int length = lstrlenW(folder);
	return StrCmpNIW(path, folder, length) ? path : path + length;
}

static void put(const WCHAR *name)
{
	WCHAR path[MAX_PATH];
	lstrcpyW(path, folder);
	lstrcatW(path, name);
	CloseHandle(CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
}

static void take(const WCHAR *name)
{
	WCHAR path[MAX_PATH];
	lstrcpyW(path, folder);
	lstrcatW(path, name);
	SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
	if (!DeleteFileW(path))
		RemoveDirectoryW(path);
}

#ifndef SHOW_LINES
/* Newer versions of Windows only have the names, which old programs still ask for. */
static BOOL texts(void)
{
	int (WINAPI *const wide)(LPCWSTR, LPCWSTR, int) = call("StrNCmpW");
	int (WINAPI *const narrow)(LPCSTR, LPCSTR, int) = call("StrNCmpIA");
	LPWSTR (WINAPI *const copy)(LPWSTR, LPCWSTR, int) = call("StrNCpyW");
	WCHAR out[8] = L"#######";
	return wide && narrow && copy && !wide(L"abc", L"abd", 2) && wide(L"abc", L"abd", 3) < 0 && wide(L"b", L"a", 1) > 0 && !narrow("ABc", "abd", 2) &&
		narrow("ABc", "abd", 3) < 0 && copy(out, L"longer", 4) == out && !lstrcmpW(out, L"lon");
}
#endif

static void paths(void)
{
	void (WINAPI *const whole)(LPWSTR) = call("PathQualify");
	int (WINAPI *const resolve)(LPWSTR, PZPCWSTR, UINT) = call("PathResolve");
	BOOL (WINAPI *const unique)(LPWSTR, UINT, LPCWSTR, LPCWSTR, LPCWSTR) = call("PathMakeUniqueName");
	BOOL (WINAPI *const share)(HWND, LPWSTR, UINT) = call("SHValidateUNC");
	static const WCHAR *const names[] = {L"a.txt", L"tool", L"missing", L"in\\b.txt", L"C:\\Windows", L"notepad", L"notepad.exe", L"in\\tool", L"C:\\no\\where", L"http://a.b/c"};
	static const UINT ways[] = {0, PRF_VERIFYEXISTS, PRF_TRYPROGRAMEXTENSIONS, PRF_VERIFYEXISTS | PRF_FIRSTDIRDEF, PRF_TRYPROGRAMEXTENSIONS | PRF_FIRSTDIRDEF};
	const WCHAR *const folders[] = {folder, NULL};
	WCHAR text[MAX_PATH];
	SetCurrentDirectoryW(folder);
	if (whole) {
		lstrcpyW(text, L"in\\..\\x.txt");
		whole(text);
		note("whole [%S]", after(text));
		lstrcpyW(text, L"C:\\a\\.\\b");
		whole(text);
		note(" [%S]\n", text);
	}
	for (int way = 0; resolve && way < (int)ARRAYSIZE(ways); ++way)
		for (int index = 0; index < (int)ARRAYSIZE(names); ++index) {
			/* Without an extension a machine may have something of this name. */
			if (!ways[way] && index == 5)
				continue;
			lstrcpyW(text, names[index]);
			const int answer = resolve(text, (PZPCWSTR)folders, ways[way]);
			CharLowerW(text);
			note("resolve %x %d: %d [%S]\n", ways[way], index, answer, after(text));
		}
	if (unique) {
		static const struct {
			const WCHAR *small, *large;
			UINT room;
		} cases[] = {{NULL, L"New file.txt", MAX_PATH}, {NULL, L"a.txt", MAX_PATH}, {NULL, L"a (1).txt", MAX_PATH}, {NULL, L"a (3).txt", MAX_PATH}, {L"SHORT.TXT", NULL, MAX_PATH},
			{NULL, L"a.txt", 10}, {L"a.txt", NULL, MAX_PATH}, {NULL, L"in", MAX_PATH}};
		for (int index = 0; index < (int)ARRAYSIZE(cases); ++index) {
			lstrcpyW(text, L"#");
			const BOOL made = unique(text, cases[index].room, cases[index].small, cases[index].large, folder);
			note("unique %d: %d [%S]\n", index, made, after(text));
		}
	}
	if (share) {
		lstrcpyW(text, L"C:\\Windows");
		note("share %d\n", share(NULL, text, 0));
	}
}

static void links(void)
{
	BOOL (WINAPI *const wide)(LPCWSTR, LPCWSTR, LPWSTR, BOOL *, UINT) = call("SHGetNewLinkInfoW");
	BOOL (WINAPI *const narrow)(LPCSTR, LPCSTR, LPSTR, BOOL *, UINT) = call("SHGetNewLinkInfoA");
	static const WCHAR *const names[] = {L"a.txt", L"in", L"old.lnk", L"missing.exe", L"C:\\", L"page.url"};
	static const UINT ways[] = {0, SHGNLI_PREFIXNAME, SHGNLI_NOUNIQUE, SHGNLI_NOLNK};
	if (!wide || !narrow)
		return;
	for (int way = 0; way < (int)ARRAYSIZE(ways); ++way)
		for (int index = 0; index < (int)ARRAYSIZE(names); ++index) {
			WCHAR target[MAX_PATH], out[MAX_PATH] = L"#";
			BOOL copied = 7;
			PathCombineW(target, folder, names[index]);
			const BOOL made = wide(target, folder, out, &copied, ways[way]);
			/* A drive has a name of its own on every machine. */
			const WCHAR *drive = index == 4 ? StrStrW(out, L" (C") : NULL;
			note("link %x %d: %d copy %d [%S]\n", ways[way], index, made, copied, drive ? drive : after(out));
		}
	char where[MAX_PATH], out[MAX_PATH] = "";
	BOOL copied = 7;
	WideCharToMultiByte(CP_ACP, 0, folder, -1, where, MAX_PATH, NULL, NULL);
	note("narrow %d", narrow("C:\\Windows\\win.ini", where, out, &copied, 0));
	note(" %d [%s]\n", copied, PathFindFileNameA(out));
}

static void localized(void)
{
	HRESULT (WINAPI *const get)(LPCWSTR, LPWSTR, UINT, int *) = call("SHGetLocalizedName");
	HRESULT (WINAPI *const set)(LPCWSTR, LPCWSTR, int) = call("SHSetLocalizedName");
	HRESULT (WINAPI *const drop)(LPCWSTR) = call("SHRemoveLocalizedName");
	static const WCHAR *const names[] = {L"a.txt", L"in", L"missing"};
	if (!get || !set || !drop)
		return;
	for (int index = 0; index < (int)ARRAYSIZE(names); ++index) {
		WCHAR path[MAX_PATH], module[MAX_PATH] = L"#";
		int id = 7;
		PathCombineW(path, folder, names[index]);
		note("named %d: %x", index, get(path, module, MAX_PATH, &id));
		note(" %d", id);
		note(" set %x", set(path, L"%SystemRoot%\\system32\\shell32.dll", 4112));
		note(" get %x", get(path, module, MAX_PATH, &id));
		note(" %d [%S]", id, PathFindFileNameW(module));
		note(" small %x", get(path, module, 4, &id));
		note(" drop %x", drop(path));
		note(" get %x\n", get(path, module, MAX_PATH, &id));
	}
}

/* ---- menus ---- */

static void show_menu(HMENU menu, int deep)
{
	for (int index = 0; index < GetMenuItemCount(menu); ++index) {
		WCHAR text[32] = L"";
		MENUITEMINFOW item = {.cbSize = sizeof item, .fMask = MIIM_ID | MIIM_FTYPE | MIIM_SUBMENU | MIIM_STATE | MIIM_STRING, .dwTypeData = text, .cch = 32};
		GetMenuItemInfoW(menu, (UINT)index, TRUE, &item);
		if (item.fType & MFT_SEPARATOR)
			note(" -");
		else if (item.hSubMenu) {
			note(" %S:{", text);
			show_menu(item.hSubMenu, deep + 1);
			note(" }");
		} else
			note(" %S:%d%s", text, (int)item.wID, item.fState & MFS_CHECKED ? "+" : "");
	}
}

static void menus(void)
{
	UINT (WINAPI *const merge)(HMENU, HMENU, UINT, UINT, UINT, ULONG) = call("Shell_MergeMenus");
	if (!merge)
		return;
	for (ULONG flags = 0; flags < 8; ++flags)
		for (int place = -1; place < 4; ++place) {
			const HMENU to = CreatePopupMenu(), from = CreatePopupMenu(), below = CreatePopupMenu();
			AppendMenuW(to, 0, 1, L"A");
			AppendMenuW(to, MF_SEPARATOR, 0, NULL);
			AppendMenuW(to, 0, 2, L"B");
			AppendMenuW(below, 0, 5, L"in");
			AppendMenuW(below, MF_SEPARATOR, 0, NULL);
			AppendMenuW(below, 0, 9, L"far");
			AppendMenuW(from, MF_SEPARATOR, 0, NULL);
			AppendMenuW(from, MF_CHECKED, 3, L"x");
			AppendMenuW(from, MF_SEPARATOR, 0, NULL);
			AppendMenuW(from, MF_SEPARATOR, 0, NULL);
			AppendMenuW(from, MF_POPUP, (UINT_PTR)below, L"sub");
			AppendMenuW(from, 0, 40, L"high");
			AppendMenuW(from, 0, 4, L"y");
			AppendMenuW(from, MF_SEPARATOR, 0, NULL);
			note("merge %x at %d: %u", flags, place, merge(to, from, (UINT)place, 100, 130, flags));
			show_menu(to, 0);
			note("\n");
			DestroyMenu(to);
			DestroyMenu(from);
		}
}

/* ---- pages ---- */

static int objects;

static HRESULT STDMETHODCALLTYPE page_query(IShellPropSheetExt *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IShellPropSheetExt) ? self : NULL;
	objects += *out != NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE page_more(IShellPropSheetExt *self) { return (ULONG)++objects; }
static ULONG STDMETHODCALLTYPE page_less(IShellPropSheetExt *self) { return (ULONG)--objects; }

static HRESULT STDMETHODCALLTYPE page_add(IShellPropSheetExt *self, LPFNADDPROPSHEETPAGE add, LPARAM value)
{
	const BOOL first = add((HPROPSHEETPAGE)11, value), second = add((HPROPSHEETPAGE)12, value);
	return first && !second ? S_OK : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE page_replace(IShellPropSheetExt *self, EXPPS page, LPFNADDPROPSHEETPAGE add, LPARAM value)
{
	return page == 3 && add((HPROPSHEETPAGE)13, value) ? S_OK : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE class_query(IClassFactory *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE class_count(IClassFactory *self) { return 1; }

static HRESULT STDMETHODCALLTYPE class_create(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	static IShellPropSheetExtVtbl table = {page_query, page_more, page_less, page_add, page_replace};
	static IShellPropSheetExt page = {&table};
	return page_query(&page, iid, out);
}

static HRESULT STDMETHODCALLTYPE class_lock(IClassFactory *self, BOOL locked) { return S_OK; }

static BOOL CALLBACK take_page(HPROPSHEETPAGE page, LPARAM value)
{
	return (value == 5 && (INT_PTR)page == 11) || (value == 6 && (INT_PTR)page == 13);
}

#ifndef SHOW_LINES
/* Windows starts only the handlers of a library, so here is what the calls are for. */
static BOOL pages(void)
{
	static const WCHAR path[] = L"Software\\Raven pages\\shellex\\PropertySheetHandlers\\{5a7c1c8e-91a3-4a63-9a4f-6d1f2f8b0c11}";
	static const CLSID class = {0x5a7c1c8e, 0x91a3, 0x4a63, {0x9a, 0x4f, 0x6d, 0x1f, 0x2f, 0x8b, 0x0c, 0x11}};
	static IClassFactoryVtbl table = {class_query, class_count, class_count, class_create, class_lock};
	static IClassFactory factory = {&table};
	HPSXA (WINAPI *const open)(HKEY, LPCWSTR, UINT) = call("SHCreatePropSheetExtArray");
	UINT (WINAPI *const add)(HPSXA, LPFNADDPROPSHEETPAGE, LPARAM) = call("SHAddFromPropSheetExtArray");
	UINT (WINAPI *const replace)(HPSXA, UINT, LPFNADDPROPSHEETPAGE, LPARAM) = call("SHReplaceFromPropSheetExtArray");
	void (WINAPI *const close)(HPSXA) = call("SHDestroyPropSheetExtArray");
	DWORD number = 0;
	HKEY key;
	if (!open || !add || !replace || !close)
		return FALSE;
	CoRegisterClassObject(&class, (IUnknown *)&factory, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &number);
	RegCreateKeyW(HKEY_CURRENT_USER, path, &key);
	RegCloseKey(key);
	const HPSXA list = open(HKEY_CURRENT_USER, L"Software\\Raven pages", 4);
	const UINT added = add(list, take_page, 5), instead = replace(list, 3, take_page, 6);
	const BOOL held = objects > 0;
	close(list);
	SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Raven pages");
	CoRevokeClassObject(number);
	return added == 1 && instead == 1 && held && !objects;
}
#endif

static void settings(void)
{
	void (WINAPI *const both)(LPSHELLSTATEW, DWORD, BOOL) = call("SHGetSetSettings");
	static const WCHAR where[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
	SHELLSTATEW state = {0};
	DWORD value = 0, size = sizeof value;
	if (!both)
		return;
	both(&state, SSF_SHOWEXTENSIONS | SSF_SHOWALLOBJECTS, FALSE);
	const SHELLSTATEW before = state;
	state.fShowExtensions = state.fShowAllObjects = 1;
	both(&state, SSF_SHOWEXTENSIONS | SSF_SHOWALLOBJECTS, TRUE);
	SHGetValueW(HKEY_CURRENT_USER, where, L"HideFileExt", NULL, &value, &size);
	note("settings hide %u", value);
	size = sizeof value;
	SHGetValueW(HKEY_CURRENT_USER, where, L"Hidden", NULL, &value, &size);
	note(" shown %u", value);
	state.fShowExtensions = state.fShowAllObjects = 0;
	both(&state, SSF_SHOWEXTENSIONS | SSF_SHOWALLOBJECTS, FALSE);
	note(" read %d %d", (int)state.fShowExtensions & 1, (int)state.fShowAllObjects & 1);
	state.fShowExtensions = state.fShowAllObjects = 0;
	both(&state, SSF_SHOWEXTENSIONS | SSF_SHOWALLOBJECTS, TRUE);
	size = sizeof value;
	SHGetValueW(HKEY_CURRENT_USER, where, L"Hidden", NULL, &value, &size);
	note(" hidden %u\n", value);
	state = before;
	both(&state, SSF_SHOWEXTENSIONS | SSF_SHOWALLOBJECTS, TRUE);
}

/* ---- properties ---- */

static void properties(void)
{
	static const FMTID format = {0x6b1c2f10, 0x2f77, 0x4d51, {0x8e, 0x21, 0x13, 0x0a, 0x5c, 0x77, 0x90, 0x02}};
	HRESULT (WINAPI *const create)(IPropertySetStorage *, REFFMTID, const CLSID *, DWORD, DWORD, DWORD, IPropertyStorage **, UINT *) = call("SHPropStgCreate");
	HRESULT (WINAPI *const read)(IPropertyStorage *, UINT, ULONG, const PROPSPEC *, PROPVARIANT *) = call("SHPropStgReadMultiple");
	HRESULT (WINAPI *const write)(IPropertyStorage *, UINT *, ULONG, const PROPSPEC *, PROPVARIANT *, PROPID) = call("SHPropStgWriteMultiple");
	static const DWORD ways[] = {OPEN_EXISTING, OPEN_ALWAYS, OPEN_EXISTING, CREATE_ALWAYS};
	const DWORD mode = STGM_READWRITE | STGM_SHARE_EXCLUSIVE;
	IStorage *storage = NULL;
	IPropertySetStorage *sets = NULL;
	if (!create || !read || !write)
		return;
	StgCreateStorageEx(NULL, mode | STGM_CREATE | STGM_DELETEONRELEASE, STGFMT_STORAGE, 0, NULL, NULL, &IID_IStorage, (void **)&storage);
	IStorage_QueryInterface(storage, &IID_IPropertySetStorage, (void **)&sets);
	for (int index = 0; index < (int)ARRAYSIZE(ways); ++index) {
		IPropertyStorage *made = NULL;
		UINT page = 7;
		const PROPSPEC name = {PRSPEC_PROPID, {.propid = 5}};
		PROPVARIANT value = {.vt = VT_LPSTR}, got = {0};
		note("properties %d: %x", index, create(sets, &format, NULL, PROPSETFLAG_ANSI, mode, ways[index], &made, &page));
		note(" page %u", page);
		if (made) {
			note(" read %x", read(made, page, 1, &name, &got));
			note(" %u [%s]", got.vt, got.vt == VT_LPSTR ? got.pszVal : "");
			PropVariantClear(&got);
			value.pszVal = (char *)"caf\xe9";
			note(" write %x", write(made, &page, 1, &name, &value, 2));
			note(" page %u", page);
			IPropertyStorage_Release(made);
		}
		note("\n");
	}
	IPropertySetStorage_Release(sets);
	IStorage_Release(storage);
}

int raven_entry(void)
{
	static const WCHAR *const files[] = {L"a.txt", L"a (1).txt", L"tool.exe", L"old.lnk", L"page.url", L"in\\b.txt", L"in\\tool.bat"};
	WCHAR path[MAX_PATH], before[MAX_PATH];
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	shell = LoadLibraryW(L"shell32.dll");
	GetTempPathW(MAX_PATH, path);
	GetLongPathNameW(path, folder, MAX_PATH);
	lstrcatW(folder, L"raven parts\\");
	CreateDirectoryW(folder, NULL);
	lstrcpyW(path, folder);
	lstrcatW(path, L"in");
	CreateDirectoryW(path, NULL);
	for (int index = 0; index < (int)ARRAYSIZE(files); ++index)
		put(files[index]);
	GetCurrentDirectoryW(MAX_PATH, before);
#ifndef SHOW_LINES
	if (!texts())
		note("the old names are not right\n");
#endif
	paths();
	links();
	localized();
	menus();
#ifndef SHOW_LINES
	if (!pages())
		note("the added pages are not right\n");
#endif
	settings();
	properties();
	SetCurrentDirectoryW(before);
	for (int index = 0; index < (int)ARRAYSIZE(files); ++index)
		take(files[index]);
	take(L"desktop.ini");
	take(L"in\\desktop.ini");
	take(L"in");
	take(L"");
	measured_end();
	return 0;
}
