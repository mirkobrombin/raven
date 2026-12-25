/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: Shell.Application itself. */
#include "shelldisp.h"

typedef struct {
	thing base;
} shell;

static HRESULT WINAPI shell_Application(shell *self, IDispatch **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = (IDispatch *)self;
	thing_AddRef(self);
	return S_OK;
}

/* ---- folders ---- */

static HRESULT WINAPI shell_NameSpace(shell *self, VARIANT which, IDispatch **out)
{
	place *where;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	where = place_of(&which);
	if (!where || (!where->folder && !where->archive)) {
		place_free(where);
		return S_FALSE;
	}
	return folder_create(where, out);
}

static HRESULT WINAPI shell_BrowseForFolder(shell *self, LONG window, BSTR title, LONG options, VARIANT root, IDispatch **out)
{
	place *const top = place_of(&root);
	BROWSEINFOW request = {.hwndOwner = (HWND)(LONG_PTR)window, .lpszTitle = title ? title : L"", .ulFlags = (UINT)options};
	WCHAR *const path = top ? place_path(top) : NULL;
	PIDLIST_ABSOLUTE chosen;
	IShellItem *item;
	place *where = NULL;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	request.pidlRoot = path ? ILCreateFromPathW(path) : NULL;
	chosen = SHBrowseForFolderW(&request);
	ILFree((PIDLIST_RELATIVE)request.pidlRoot);
	release_memory(path);
	place_free(top);
	if (!chosen)
		return S_FALSE;
	if (SUCCEEDED(SHCreateItemFromIDList(chosen, &IID_IShellItem, (void **)&item))) {
		where = place_from(item);
		IShellItem_Release(item);
	}
	ILFree(chosen);
	return where ? folder_create(where, out) : S_FALSE;
}

static HRESULT open_folder(const VARIANT *which, const WCHAR *verb)
{
	place *const where = place_of(which);
	if (!where)
		return S_FALSE;
	run_verb(where, verb, NULL);
	place_free(where);
	return S_OK;
}

static HRESULT WINAPI shell_Open(shell *self, VARIANT which) { return open_folder(&which, L"open"); }
static HRESULT WINAPI shell_Explore(shell *self, VARIANT which) { return open_folder(&which, L"explore"); }
static HRESULT WINAPI shell_Windows(shell *self, IDispatch **out) { return out ? windows_create(out) : E_INVALIDARG; }

/* ---- windows ---- */

static HWND lowered[256];
static int lowered_count;

static BOOL CALLBACK lower_window(HWND window, LPARAM context)
{
	if (IsWindowVisible(window) && !IsIconic(window) && GetWindowLongW(window, GWL_STYLE) & WS_MINIMIZEBOX && lowered_count < (int)ARRAYSIZE(lowered)) {
		lowered[lowered_count++] = window;
		ShowWindowAsync(window, SW_MINIMIZE);
	}
	return TRUE;
}

static HRESULT WINAPI shell_MinimizeAll(shell *self)
{
	lowered_count = 0;
	EnumWindows(lower_window, 0);
	return S_OK;
}

static HRESULT WINAPI shell_UndoMinimizeAll(shell *self)
{
	while (lowered_count)
		ShowWindowAsync(lowered[--lowered_count], SW_RESTORE);
	return S_OK;
}

static HRESULT WINAPI shell_ToggleDesktop(shell *self) { return lowered_count ? shell_UndoMinimizeAll(self) : shell_MinimizeAll(self); }

/* The desktop is the host's: it lays windows out, shuts down and shows its own panels when its user says so, not when a script does. */
static HRESULT WINAPI shell_desktop_matter(shell *self) { return S_OK; }

/* ---- running ---- */

static HRESULT WINAPI shell_ControlPanelItem(shell *self, BSTR name)
{
	ShellExecuteW(NULL, NULL, L"control.exe", name, NULL, SW_SHOWNORMAL);
	return S_OK;
}

static HRESULT WINAPI shell_ShellExecute(shell *self, BSTR file, VARIANT arguments, VARIANT directory, VARIANT verb, VARIANT show)
{
	const WCHAR *const operation = given_text(&verb);
	ShellExecuteW(NULL, operation && *operation ? operation : NULL, file, given_text(&arguments), given_text(&directory), (int)given_number(&show, SW_SHOWNORMAL));
	return S_OK;
}

static HRESULT WINAPI shell_AddToRecent(shell *self, VARIANT file, BSTR category)
{
	const WCHAR *const path = given_text(&file);
	SHAddToRecentDocs(SHARD_PATHW, path);
	return S_OK;
}

static HRESULT WINAPI shell_FindPrinter(shell *self, BSTR name, BSTR location, BSTR model) { return S_OK; }

/* ---- what the system is and may ---- */

static BOOL policy(const WCHAR *group, const WCHAR *name, DWORD *value)
{
	static const HKEY roots[] = {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER};
	WCHAR *const key = joined(L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies", L'\\', group);
	UINT index;
	BOOL found = FALSE;
	for (index = 0; key && index < ARRAYSIZE(roots) && !found; ++index) {
		DWORD size = sizeof *value;
		found = !RegGetValueW(roots[index], key, name, RRF_RT_REG_DWORD, NULL, value, &size);
	}
	release_memory(key);
	return found;
}

static HRESULT WINAPI shell_IsRestricted(shell *self, BSTR group, BSTR name, LONG *out)
{
	DWORD value = 0;
	if (!out || !group || !name)
		return E_INVALIDARG;
	policy(group, name, &value);
	*out = (LONG)value;
	return S_OK;
}

static HRESULT WINAPI shell_ExplorerPolicy(shell *self, BSTR name, VARIANT *out)
{
	DWORD value;
	if (!out || !name)
		return E_INVALIDARG;
	out->vt = VT_EMPTY;
	if (policy(L"Explorer", name, &value)) {
		out->vt = VT_I4;
		out->lVal = (LONG)value;
	}
	return S_OK;
}

static HRESULT WINAPI shell_GetSetting(shell *self, LONG setting, VARIANT_BOOL *out)
{
	SHELLSTATEW state = {0};
	BOOL value = FALSE;
	if (!out)
		return E_INVALIDARG;
	SHGetSetSettings((SHELLSTATE *)&state, (DWORD)setting, FALSE);
	switch (setting) {
	case SSF_SHOWALLOBJECTS:
		value = state.fShowAllObjects;
		break;
	case SSF_SHOWEXTENSIONS:
		value = state.fShowExtensions;
		break;
	case SSF_SHOWCOMPCOLOR:
		value = state.fShowCompColor;
		break;
	case SSF_SHOWSYSFILES:
		value = state.fShowSysFiles;
		break;
	case SSF_DOUBLECLICKINWEBVIEW:
		value = state.fDoubleClickInWebView;
		break;
	case SSF_SHOWINFOTIP:
		value = state.fShowInfoTip;
		break;
	default:
		break;
	}
	*out = value ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static HRESULT give_boolean(VARIANT *out, BOOL value)
{
	if (!out)
		return E_INVALIDARG;
	out->vt = VT_BOOL;
	out->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI shell_GetSystemInformation(shell *self, BSTR name, VARIANT *out)
{
	SYSTEM_INFO system;
	MEMORYSTATUSEX memory = {.dwLength = sizeof memory};
	DWORD speed = 0, size = sizeof speed;
	if (!out || !name)
		return E_INVALIDARG;
	GetNativeSystemInfo(&system);
	out->vt = VT_I4;
	if (!lstrcmpiW(name, L"DoubleClickTime")) {
		out->lVal = (LONG)GetDoubleClickTime();
	} else if (!lstrcmpiW(name, L"ProcessorLevel")) {
		out->lVal = system.wProcessorLevel;
	} else if (!lstrcmpiW(name, L"ProcessorArchitecture")) {
		out->lVal = system.wProcessorArchitecture;
	} else if (!lstrcmpiW(name, L"ProcessorSpeed")) {
		RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", RRF_RT_REG_DWORD, NULL, &speed, &size);
		out->lVal = (LONG)speed;
	} else if (!lstrcmpiW(name, L"PhysicalMemoryInstalled")) {
		GlobalMemoryStatusEx(&memory);
		out->vt = VT_R8;
		out->dblVal = (double)memory.ullTotalPhys;
	} else if (!StrCmpNIW(name, L"IsOS_", 5)) {
		return give_boolean(out, !lstrcmpiW(name + 5, L"Professional") && IsOS(OS_PROFESSIONAL));
	} else if (!lstrcmpiW(name, L"DirectoryServiceAvailable")) {
		return give_boolean(out, FALSE);
	} else {
		out->vt = VT_EMPTY;
		return S_FALSE;
	}
	return S_OK;
}

/* ---- services ---- */

static SC_HANDLE open_service(const WCHAR *name, DWORD access, SC_HANDLE *manager)
{
	SC_HANDLE service;
	*manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
	service = *manager && name ? OpenServiceW(*manager, name, access) : NULL;
	if (!service && *manager)
		CloseServiceHandle(*manager);
	return service;
}
