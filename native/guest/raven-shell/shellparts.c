/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: parts programs that look like the shell are made of: menus put together, pages other programs add to a sheet,
 * properties in the code page of their storage, and how folders are shown. */
#define SSF_SHOWSTATUSBAR 0x04000000
#include "items.h"
#include <prsht.h>
#include <commctrl.h>

/* ---- menus ---- */

static BOOL is_line(HMENU menu, int place)
{
	return place >= 0 && place < GetMenuItemCount(menu) && GetMenuState(menu, (UINT)place, MF_BYPOSITION) & MF_SEPARATOR;
}

/* Puts the items of one menu in another, with their numbers moved up; answers the number after the highest one. A line that would come first
 * or after another is left out, but those between the items stay as they are, and the menus below are copies. */
UINT WINAPI Shell_MergeMenus(HMENU to, HMENU from, UINT place, UINT added, UINT highest, ULONG flags)
{
	UINT answer = added;
	if (!to || !from)
		return answer;
	place = min(place, (UINT)GetMenuItemCount(to));
	const BOOL parted = !place || is_line(to, (int)place - 1), more_after = place < (UINT)GetMenuItemCount(to) && !is_line(to, (int)place);
	if (flags & MM_ADDSEPARATOR && !parted && !is_line(from, 0))
		InsertMenuW(to, place++, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
	for (int index = 0, last = GetMenuItemCount(from); index < last; ++index) {
		WCHAR text[256] = L"";
		MENUITEMINFOW item = {.cbSize = sizeof item, .fMask = MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_CHECKMARKS | MIIM_FTYPE | MIIM_DATA | MIIM_STRING | MIIM_BITMAP,
			.dwTypeData = text, .cch = ARRAYSIZE(text)};
		if (!GetMenuItemInfoW(from, (UINT)index, TRUE, &item))
			continue;
		const BOOL line = (item.fType & MFT_SEPARATOR) != 0, numbered = !line && (!item.hSubMenu || flags & MM_SUBMENUSHAVEIDS);
		if (line && !index && parted && !(flags & MM_DONTREMOVESEPS))
			continue;
		if (numbered && (item.wID > highest || item.wID + added > highest))
			continue;
		if (numbered) {
			item.wID += added;
			answer = max(answer, item.wID + 1);
		} else if (!line) {
			item.fMask &= ~MIIM_ID;
		}
		if (item.hSubMenu) {
			const HMENU below = CreatePopupMenu();
			const UINT most = Shell_MergeMenus(below, item.hSubMenu, 0, added, highest, flags & MM_SUBMENUSHAVEIDS);
			item.hSubMenu = below;
			answer = max(answer, most);
		}
		if (InsertMenuItemW(to, place, TRUE, &item))
			++place;
	}
	if (flags & MM_ADDSEPARATOR && more_after)
		InsertMenuW(to, place, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
	return answer;
}

/* ---- pages of a sheet ---- */

/* The objects of the classes a key lists that add pages. */
typedef struct {
	UINT count, room;
	IShellPropSheetExt *handlers[1];
} PageHandlers;

static IShellPropSheetExt *open_handler(HKEY key, const WCHAR *name, IDataObject *data)
{
	WCHAR text[64] = L"";
	LONG size = sizeof text;
	CLSID class;
	IShellPropSheetExt *handler = NULL;
	IShellExtInit *start = NULL;
	if (RegQueryValueW(key, name, text, &size) || !*text)
		lstrcpynW(text, name, ARRAYSIZE(text));
	if (FAILED(CLSIDFromString(text, &class)) || FAILED(CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, &IID_IShellPropSheetExt, (void **)&handler)))
		return NULL;
	if (SUCCEEDED(IShellPropSheetExt_QueryInterface(handler, &IID_IShellExtInit, (void **)&start))) {
		const HRESULT status = IShellExtInit_Initialize(start, NULL, data, key);
		IShellExtInit_Release(start);
		if (FAILED(status)) {
			IShellPropSheetExt_Release(handler);
			return NULL;
		}
	}
	return handler;
}

static HPSXA WINAPI SHCreatePropSheetExtArrayEx(HKEY key, LPCWSTR path, UINT room, IDataObject *data)
{
	WCHAR where[MAX_PATH], name[128];
	HKEY list;
	PageHandlers *const made = LocalAlloc(LMEM_ZEROINIT, sizeof *made + room * sizeof(void *));
	if (!made)
		return NULL;
	made->room = room;
	if (!path || lstrlenW(path) + 32 >= MAX_PATH)
		return (HPSXA)made;
	wsprintfW(where, L"%s\\shellex\\PropertySheetHandlers", path);
	if (RegOpenKeyExW(key, where, 0, KEY_READ, &list))
		return (HPSXA)made;
	for (DWORD index = 0; made->count < room && !RegEnumKeyW(list, index, name, ARRAYSIZE(name)); ++index)
		if ((made->handlers[made->count] = open_handler(list, name, data)))
			++made->count;
	RegCloseKey(list);
	return (HPSXA)made;
}

HPSXA WINAPI SHCreatePropSheetExtArray(HKEY key, LPCWSTR path, UINT room) { return SHCreatePropSheetExtArrayEx(key, path, room, NULL); }

void WINAPI SHDestroyPropSheetExtArray(HPSXA array)
{
	PageHandlers *const list = (PageHandlers *)array;
	for (UINT index = 0; list && index < list->count; ++index)
		IShellPropSheetExt_Release(list->handlers[index]);
	LocalFree(list);
}

typedef struct {
	LPFNADDPROPSHEETPAGE add;
	LPARAM value;
	UINT count;
} Pages;

static BOOL CALLBACK count_page(HPROPSHEETPAGE page, LPARAM value)
{
	Pages *pages = (Pages *)value;
	const BOOL added = pages->add(page, pages->value);
	pages->count += added != 0;
	return added;
}

UINT WINAPI SHAddFromPropSheetExtArray(HPSXA array, LPFNADDPROPSHEETPAGE add, LPARAM value)
{
	const PageHandlers *const list = (const PageHandlers *)array;
	Pages pages = {add, value, 0};
	for (UINT index = 0; list && index < list->count; ++index)
		IShellPropSheetExt_AddPages(list->handlers[index], count_page, (LPARAM)&pages);
	return pages.count;
}

UINT WINAPI SHReplaceFromPropSheetExtArray(HPSXA array, UINT page, LPFNADDPROPSHEETPAGE add, LPARAM value)
{
	const PageHandlers *const list = (const PageHandlers *)array;
	Pages pages = {add, value, 0};
	for (UINT index = 0; list && index < list->count; ++index)
		IShellPropSheetExt_ReplacePage(list->handlers[index], page, count_page, (LPARAM)&pages);
	return pages.count;
}

/* ---- properties ---- */

static const PROPSPEC code_page = {PRSPEC_PROPID, {PID_CODEPAGE}};

static UINT page_of(IPropertyStorage *properties)
{
	PROPVARIANT value;
	const HRESULT status = IPropertyStorage_ReadMultiple(properties, 1, &code_page, &value);
	const UINT page = status == S_OK && value.vt == VT_I2 ? (USHORT)value.iVal : 0;
	PropVariantClear(&value);
	return page;
}

/* Narrow texts in the page of the storage come out in that of the program. */
static void to_program_page(PROPVARIANT *value, UINT page)
{
	if (value->vt != VT_LPSTR || !value->pszVal || page == GetACP() || !page)
		return;
	const int length = page == 1200 ? lstrlenW((const WCHAR *)value->pszVal) + 1 : MultiByteToWideChar(page, 0, value->pszVal, -1, NULL, 0);
	WCHAR *const wide = LocalAlloc(LMEM_FIXED, (SIZE_T)length * sizeof(WCHAR));
	if (!wide)
		return;
	if (page == 1200)
		CopyMemory(wide, value->pszVal, (SIZE_T)length * sizeof(WCHAR));
	else
		MultiByteToWideChar(page, 0, value->pszVal, -1, wide, length);
	const int needed = WideCharToMultiByte(CP_ACP, 0, wide, length, NULL, 0, NULL, NULL);
	char *const text = CoTaskMemAlloc((SIZE_T)needed);
	if (text) {
		WideCharToMultiByte(CP_ACP, 0, wide, length, text, needed, NULL, NULL);
		CoTaskMemFree(value->pszVal);
		value->pszVal = text;
	}
	LocalFree(wide);
}

HRESULT WINAPI SHPropStgReadMultiple(IPropertyStorage *properties, UINT page, ULONG count, const PROPSPEC *names, PROPVARIANT *values)
{
	const HRESULT status = IPropertyStorage_ReadMultiple(properties, count, names, values);
	if (status != S_OK)
		return FAILED(status) ? status : E_FAIL;
	if (!page)
		page = page_of(properties);
	for (ULONG index = 0; index < count; ++index)
		to_program_page(&values[index], page);
	return status;
}

HRESULT WINAPI SHPropStgWriteMultiple(IPropertyStorage *properties, UINT *page, ULONG count, const PROPSPEC *names, PROPVARIANT *values, PROPID first)
{
	const UINT known = page && *page ? *page : page_of(properties);
	if (page)
		*page = known;
	return IPropertyStorage_WriteMultiple(properties, count, names, values, first);
}

HRESULT WINAPI SHPropStgCreate(IPropertySetStorage *sets, REFFMTID format, const CLSID *class, DWORD flags, DWORD mode, DWORD how, IPropertyStorage **out, UINT *page)
{
	if (!sets || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (page)
		*page = 0;
	HRESULT status = IPropertySetStorage_Open(sets, format, mode, out);
	if (SUCCEEDED(status) && how == CREATE_ALWAYS) {
		IPropertyStorage_Release(*out);
		*out = NULL;
		IPropertySetStorage_Delete(sets, format);
		status = STG_E_FILENOTFOUND;
	}
	if (status == STG_E_FILENOTFOUND && how != OPEN_EXISTING)
		status = IPropertySetStorage_Create(sets, format, class, flags, mode, out);
	if (SUCCEEDED(status) && page)
		*page = page_of(*out);
	return status;
}

/* ---- how folders are shown ---- */

/* The settings with a value under Explorer's key, by the bit that asks for each and the word and the bit of the state it is in. */
static const struct {
	DWORD asked;
	const WCHAR *name;
	int word, bit;
	/* Whether the value says the opposite. */
	BOOL opposite;
} settings[] = {{SSF_SHOWALLOBJECTS, L"Hidden", 0, 0, FALSE}, {SSF_SHOWEXTENSIONS, L"HideFileExt", 0, 1, TRUE}, {SSF_SHOWCOMPCOLOR, L"ShowCompColor", 0, 4, FALSE},
	{SSF_DONTPRETTYPATH, L"DontPrettyPath", 0, 8, FALSE}, {SSF_MAPNETDRVBUTTON, L"MapNetDrvBtn", 0, 10, FALSE}, {SSF_SHOWINFOTIP, L"ShowInfoTip", 0, 11, FALSE},
	{SSF_HIDEICONS, L"HideIcons", 0, 12, FALSE}, {SSF_WEBVIEW, L"WebView", 0, 13, FALSE}, {SSF_FILTER, L"Filter", 0, 14, FALSE},
	{SSF_SHOWSUPERHIDDEN, L"ShowSuperHidden", 0, 15, FALSE}, {SSF_NONETCRAWLING, L"NoNetCrawling", 0, 16, FALSE}, {SSF_SEPPROCESS, L"SeparateProcess", 7, 0, FALSE},
	{SSF_AUTOCHECKSELECT, L"AutoCheckSelect", 7, 3, FALSE}, {SSF_ICONSONLY, L"IconsOnly", 7, 4, FALSE}, {SSF_SHOWTYPEOVERLAY, L"ShowTypeOverlay", 7, 5, FALSE},
	{SSF_SHOWSTATUSBAR, L"ShowStatusBar", 7, 6, FALSE}};

void WINAPI SHGetSetSettings(LPSHELLSTATE state, DWORD asked, BOOL write)
{
	static const WCHAR where[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
	HKEY key;
	if (!state)
		return;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, where, 0, NULL, 0, write ? KEY_READ | KEY_WRITE : KEY_READ, NULL, &key, NULL))
		return;
	for (int index = 0; index < ARRAYSIZE(settings); ++index) {
		DWORD value = 0, size = sizeof value, *const flags = (DWORD *)state + settings[index].word;
		const DWORD bit = 1u << settings[index].bit;
		if (!(asked & settings[index].asked))
			continue;
		if (write) {
			value = !!(*flags & bit) ^ settings[index].opposite;
			if (settings[index].asked == SSF_SHOWALLOBJECTS && !value)
				value = 2;
			RegSetValueExW(key, settings[index].name, 0, REG_DWORD, (const BYTE *)&value, sizeof value);
			continue;
		}
		*flags &= ~bit;
		if (!RegQueryValueExW(key, settings[index].name, NULL, NULL, (BYTE *)&value, &size) && (value == 1) != settings[index].opposite)
			*flags |= bit;
	}
	RegCloseKey(key);
	if (write)
		SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ShellState");
}

BOOL WINAPI ReadCabinetState(CABINETSTATE *state, int size)
{
	DWORD room = sizeof *state;
	if (!state || size < (int)sizeof *state)
		return FALSE;
	if (!SHGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\CabinetState", L"Settings", NULL, state, &room) && room == sizeof *state)
		return TRUE;
	ZeroMemory(state, sizeof *state);
	state->cLength = sizeof *state;
	state->nVersion = CABINETSTATE_VERSION;
	state->fSimpleDefault = state->fNewWindowMode = 1;
	state->fMenuEnumFilter = SHCONTF_FOLDERS | SHCONTF_NONFOLDERS;
	return FALSE;
}

/* ---- pictures of the system ---- */

BOOL WINAPI Shell_GetImageLists(HIMAGELIST *large, HIMAGELIST *small)
{
	SHFILEINFOW info;
	if (large)
		*large = (HIMAGELIST)SHGetFileInfoW(L".txt", FILE_ATTRIBUTE_NORMAL, &info, sizeof info, SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX);
	if (small)
		*small = (HIMAGELIST)SHGetFileInfoW(L".txt", FILE_ATTRIBUTE_NORMAL, &info, sizeof info, SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
	return TRUE;
}

/* ---- formatting ---- */

/* A drive here is a folder or a disk of the host's, which no program formats. */
DWORD WINAPI SHFormatDrive(HWND window, UINT drive, UINT kind, UINT how) { return SHFMT_NOFORMAT; }
