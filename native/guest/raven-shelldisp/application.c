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

static HRESULT change_service(BSTR name, const VARIANT *lasting, BOOL start, VARIANT *out)
{
	SC_HANDLE manager;
	const SC_HANDLE service = open_service(name, SERVICE_START | SERVICE_STOP | SERVICE_CHANGE_CONFIG, &manager);
	SERVICE_STATUS status;
	BOOL done = FALSE;
	if (service) {
		done = start ? StartServiceW(service, 0, NULL) : ControlService(service, SERVICE_CONTROL_STOP, &status);
		if (done && given_number(lasting, 0))
			ChangeServiceConfigW(service, SERVICE_NO_CHANGE, start ? SERVICE_AUTO_START : SERVICE_DEMAND_START, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
		CloseServiceHandle(service);
		CloseServiceHandle(manager);
	}
	return give_boolean(out, done);
}

static HRESULT WINAPI shell_ServiceStart(shell *self, BSTR name, VARIANT lasting, VARIANT *out) { return change_service(name, &lasting, TRUE, out); }
static HRESULT WINAPI shell_ServiceStop(shell *self, BSTR name, VARIANT lasting, VARIANT *out) { return change_service(name, &lasting, FALSE, out); }

static HRESULT WINAPI shell_IsServiceRunning(shell *self, BSTR name, VARIANT *out)
{
	SC_HANDLE manager;
	const SC_HANDLE service = open_service(name, SERVICE_QUERY_STATUS, &manager);
	SERVICE_STATUS status = {0};
	if (service) {
		QueryServiceStatus(service, &status);
		CloseServiceHandle(service);
		CloseServiceHandle(manager);
	}
	return give_boolean(out, status.dwCurrentState == SERVICE_RUNNING);
}

static HRESULT WINAPI shell_CanStartStopService(shell *self, BSTR name, VARIANT *out)
{
	SC_HANDLE manager;
	const SC_HANDLE service = open_service(name, SERVICE_START | SERVICE_STOP, &manager);
	if (service) {
		CloseServiceHandle(service);
		CloseServiceHandle(manager);
	}
	return give_boolean(out, service != NULL);
}

static HRESULT WINAPI shell_ShowBrowserBar(shell *self, BSTR clsid, VARIANT show, VARIANT *out) { return give_boolean(out, FALSE); }

/* ---- the object ---- */

static void *const shell_methods[] = {BASE, shell_Application, shell_Application, shell_NameSpace, shell_BrowseForFolder, shell_Windows, shell_Open, shell_Explore,
	shell_MinimizeAll, shell_UndoMinimizeAll, /* FileRun, CascadeWindows, TileVertically, TileHorizontally, ShutdownWindows, Suspend, EjectPC, SetTime,
	TrayProperties, Help, FindFiles, FindComputer, RefreshMenu */ shell_desktop_matter, shell_desktop_matter, shell_desktop_matter, shell_desktop_matter,
	shell_desktop_matter, shell_desktop_matter, shell_desktop_matter, shell_desktop_matter, shell_desktop_matter, shell_desktop_matter, shell_desktop_matter,
	shell_desktop_matter, shell_desktop_matter, shell_ControlPanelItem, shell_IsRestricted, shell_ShellExecute, shell_FindPrinter, shell_GetSystemInformation,
	shell_ServiceStart, shell_ServiceStop, shell_IsServiceRunning, shell_CanStartStopService, shell_ShowBrowserBar, shell_AddToRecent, shell_desktop_matter,
	shell_ToggleDesktop, shell_ExplorerPolicy, shell_GetSetting, shell_desktop_matter, shell_desktop_matter};

static const member shell_members[] = {{L"Application", 7, DISPATCH_PROPERTYGET, "", 'u'}, {L"Parent", 8, DISPATCH_PROPERTYGET, "", 'u'},
	{L"NameSpace", 9, DISPATCH_METHOD, "v", 'u'}, {L"BrowseForFolder", 10, DISPATCH_METHOD, "lslv", 'u', 1}, {L"Windows", 11, DISPATCH_METHOD, "", 'u'},
	{L"Open", 12, DISPATCH_METHOD, "v", 0}, {L"Explore", 13, DISPATCH_METHOD, "v", 0}, {L"MinimizeAll", 14, DISPATCH_METHOD, "", 0},
	{L"UndoMinimizeALL", 15, DISPATCH_METHOD, "", 0}, {L"FileRun", 16, DISPATCH_METHOD, "", 0}, {L"CascadeWindows", 17, DISPATCH_METHOD, "", 0},
	{L"TileVertically", 18, DISPATCH_METHOD, "", 0}, {L"TileHorizontally", 19, DISPATCH_METHOD, "", 0}, {L"ShutdownWindows", 20, DISPATCH_METHOD, "", 0},
	{L"Suspend", 21, DISPATCH_METHOD, "", 0}, {L"EjectPC", 22, DISPATCH_METHOD, "", 0}, {L"SetTime", 23, DISPATCH_METHOD, "", 0},
	{L"TrayProperties", 24, DISPATCH_METHOD, "", 0}, {L"Help", 25, DISPATCH_METHOD, "", 0}, {L"FindFiles", 26, DISPATCH_METHOD, "", 0},
	{L"FindComputer", 27, DISPATCH_METHOD, "", 0}, {L"RefreshMenu", 28, DISPATCH_METHOD, "", 0}, {L"ControlPanelItem", 29, DISPATCH_METHOD, "s", 0},
	{L"IsRestricted", 30, DISPATCH_METHOD, "ss", 'l'}, {L"ShellExecute", 31, DISPATCH_METHOD, "svvvv", 0, 4}, {L"FindPrinter", 32, DISPATCH_METHOD, "sss", 0},
	{L"GetSystemInformation", 33, DISPATCH_METHOD, "s", 'v'}, {L"ServiceStart", 34, DISPATCH_METHOD, "sv", 'v'}, {L"ServiceStop", 35, DISPATCH_METHOD, "sv", 'v'},
	{L"IsServiceRunning", 36, DISPATCH_METHOD, "s", 'v'}, {L"CanStartStopService", 37, DISPATCH_METHOD, "s", 'v'}, {L"ShowBrowserBar", 38, DISPATCH_METHOD, "sv", 'v'},
	{L"AddToRecent", 39, DISPATCH_METHOD, "vs", 0}, {L"WindowsSecurity", 40, DISPATCH_METHOD, "", 0}, {L"ToggleDesktop", 41, DISPATCH_METHOD, "", 0},
	{L"ExplorerPolicy", 42, DISPATCH_METHOD, "s", 'v'}, {L"GetSetting", 43, DISPATCH_METHOD, "l", 'b'}, {L"WindowSwitcher", 44, DISPATCH_METHOD, "", 0},
	{L"SearchCommand", 45, DISPATCH_METHOD, "", 0}};

static HRESULT shell_more(thing *self, REFIID riid, void **out)
{
	static const IID *const older[] = {&IID_IShellDispatch, &IID_IShellDispatch2, &IID_IShellDispatch3, &IID_IShellDispatch4, &IID_IShellDispatch5};
	UINT index;
	for (index = 0; index < ARRAYSIZE(older); ++index)
		if (IsEqualGUID(riid, older[index])) {
			*out = self;
			thing_AddRef(self);
			return S_OK;
		}
	return E_NOINTERFACE;
}

static const thing_kind shell_kind = {{&IID_IShellDispatch6}, shell_members, ARRAYSIZE(shell_members), NULL, shell_more, .type = L"IShellDispatch6"};

HRESULT shell_create(IDispatch **out)
{
	*out = thing_new(sizeof(shell), shell_methods, &shell_kind);
	return *out ? S_OK : E_OUTOFMEMORY;
}
