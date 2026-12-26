/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: small objects of the desktop. The pictures dragged along with the pointer and the virtual desktops are the host's
 * own; its wallpaper is what SystemParametersInfo knows, and a notification goes through the notification area. */
#define _WIN32_WINNT 0x0a00
#include "object.h"

typedef struct {
	Object object;
	Face first, second;
} Small;

/* ---- the picture of what is dragged ---- */

/* The bitmap is the helper's from here on. */
static HRESULT STDMETHODCALLTYPE source_bitmap(IDragSourceHelper2 *face, LPSHDRAGIMAGE image, IDataObject *data)
{
	if (!image || !data)
		return E_INVALIDARG;
	if (image->hbmpDragImage)
		DeleteObject(image->hbmpDragImage);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE source_window(IDragSourceHelper2 *face, HWND window, POINT *point, IDataObject *data)
{
	SHDRAGIMAGE image = {0};
	if (!data)
		return E_INVALIDARG;
	if (window && SendMessageW(window, RegisterWindowMessageW(L"ShellGetDragImage"), 0, (LPARAM)&image) && image.hbmpDragImage)
		DeleteObject(image.hbmpDragImage);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE source_flags(IDragSourceHelper2 *face, DWORD flags) { return S_OK; }

static HRESULT STDMETHODCALLTYPE target_enter(IDropTargetHelper *face, HWND window, IDataObject *data, POINT *point, DWORD effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE target_leave(IDropTargetHelper *face) { return S_OK; }
static HRESULT STDMETHODCALLTYPE target_over(IDropTargetHelper *face, POINT *point, DWORD effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE target_drop(IDropTargetHelper *face, IDataObject *data, POINT *point, DWORD effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE target_show(IDropTargetHelper *face, WINBOOL show) { return S_OK; }

static const IDragSourceHelper2Vtbl source_methods = {UNKNOWN_METHODS, source_bitmap, source_window, source_flags};
static const IDropTargetHelperVtbl target_methods = {UNKNOWN_METHODS, target_enter, target_leave, target_over, target_drop, target_show};
static const FaceEntry drag_faces[] = {FACE(Small, first, IID_IDragSourceHelper2, source_methods), FACE(Small, first, IID_IDragSourceHelper, source_methods),
	FACE(Small, second, IID_IDropTargetHelper, target_methods), NO_FACE};

HRESULT raven_make_drag_helper(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Small), drag_faces, NULL), iid, out);
}

/* ---- virtual desktops ---- */

/* The one desktop a program can see. */
static const GUID only_desktop = {0x5c1f9c6e, 0x3a0b, 0x4c57, {0x9d, 0x2e, 0x61, 0x7a, 0x44, 0x0f, 0xb8, 0x13}};

static HRESULT known_window(HWND window)
{
	return IsWindow(window) ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
}

static HRESULT STDMETHODCALLTYPE desktops_current(IVirtualDesktopManager *face, HWND window, WINBOOL *current)
{
	if (!current)
		return E_POINTER;
	*current = IsWindow(window);
	return known_window(window);
}

static HRESULT STDMETHODCALLTYPE desktops_of(IVirtualDesktopManager *face, HWND window, GUID *desktop)
{
	if (!desktop)
		return E_POINTER;
	*desktop = IsWindow(window) ? only_desktop : GUID_NULL;
	return known_window(window);
}

static HRESULT STDMETHODCALLTYPE desktops_move(IVirtualDesktopManager *face, HWND window, REFGUID desktop)
{
	return IsEqualGUID(desktop, &only_desktop) ? known_window(window) : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

static const IVirtualDesktopManagerVtbl desktops_methods = {UNKNOWN_METHODS, desktops_current, desktops_of, desktops_move};
static const FaceEntry desktops_faces[] = {FACE(Small, first, IID_IVirtualDesktopManager, desktops_methods), NO_FACE};

HRESULT raven_make_virtual_desktops(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Small), desktops_faces, NULL), iid, out);
}

/* ---- the wallpaper ---- */

#define DESKTOP_KEY L"Control Panel\\Desktop"

static HRESULT STDMETHODCALLTYPE wallpaper_set(IDesktopWallpaper *face, LPCWSTR monitor, LPCWSTR path)
{
	return SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, (void *)(path ? path : L""), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) ? S_OK
		: HRESULT_FROM_WIN32(GetLastError());
}

static HRESULT STDMETHODCALLTYPE wallpaper_get(IDesktopWallpaper *face, LPCWSTR monitor, LPWSTR *out)
{
	WCHAR path[MAX_PATH] = L"";
	if (!out)
		return E_POINTER;
	SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
	return (*out = raven_text(path)) ? S_OK : E_OUTOFMEMORY;
}

typedef struct {
	UINT wanted, seen;
	const WCHAR *name;
	WCHAR found[CCHDEVICENAME];
	RECT place;
	BOOL hit;
} MonitorSearch;

static BOOL CALLBACK look_at_monitor(HMONITOR monitor, HDC dc, RECT *place, LPARAM context)
{
	MonitorSearch *const search = (MonitorSearch *)context;
	MONITORINFOEXW about = {.cbSize = sizeof about};
	if (GetMonitorInfoW(monitor, (MONITORINFO *)&about) && (search->name ? !lstrcmpiW(search->name, about.szDevice) : search->seen == search->wanted)) {
		lstrcpynW(search->found, about.szDevice, CCHDEVICENAME);
		search->place = about.rcMonitor;
		search->hit = TRUE;
	}
	++search->seen;
	return !search->hit;
}

static HRESULT STDMETHODCALLTYPE wallpaper_monitor(IDesktopWallpaper *face, UINT index, LPWSTR *out)
{
	MonitorSearch search = {.wanted = index};
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnumDisplayMonitors(NULL, NULL, look_at_monitor, (LPARAM)&search);
	if (!search.hit)
		return E_INVALIDARG;
	return (*out = raven_text(search.found)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE wallpaper_monitors(IDesktopWallpaper *face, UINT *count)
{
	if (!count)
		return E_POINTER;
	*count = (UINT)GetSystemMetrics(SM_CMONITORS);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE wallpaper_place(IDesktopWallpaper *face, LPCWSTR monitor, RECT *place)
{
	MonitorSearch search = {.name = monitor};
	if (!monitor || !place)
		return E_POINTER;
	EnumDisplayMonitors(NULL, NULL, look_at_monitor, (LPARAM)&search);
	*place = search.place;
	return search.hit ? S_OK : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE wallpaper_set_color(IDesktopWallpaper *face, COLORREF color)
{
	const int index = COLOR_DESKTOP;
	return SetSysColors(1, &index, &color) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

static HRESULT STDMETHODCALLTYPE wallpaper_color(IDesktopWallpaper *face, COLORREF *color)
{
	if (!color)
		return E_POINTER;
	*color = GetSysColor(COLOR_DESKTOP);
	return S_OK;
}

/* WallpaperStyle by position; a tiled one is the centered one with TileWallpaper. */
static const WCHAR *const styles[] = {[DWPOS_CENTER] = L"0", [DWPOS_TILE] = L"0", [DWPOS_STRETCH] = L"2", [DWPOS_FIT] = L"6",
	[DWPOS_FILL] = L"10", [DWPOS_SPAN] = L"22"};

static HRESULT STDMETHODCALLTYPE wallpaper_set_position(IDesktopWallpaper *face, DESKTOP_WALLPAPER_POSITION position)
{
	if ((UINT)position >= ARRAYSIZE(styles))
		return E_INVALIDARG;
	const WCHAR *const style = styles[position];
	LSTATUS failure = RegSetKeyValueW(HKEY_CURRENT_USER, DESKTOP_KEY, L"WallpaperStyle", REG_SZ, style, ((DWORD)lstrlenW(style) + 1) * sizeof(WCHAR));
	if (!failure)
		failure = RegSetKeyValueW(HKEY_CURRENT_USER, DESKTOP_KEY, L"TileWallpaper", REG_SZ, position == DWPOS_TILE ? L"1" : L"0", 2 * sizeof(WCHAR));
	return HRESULT_FROM_WIN32(failure);
}

static HRESULT STDMETHODCALLTYPE wallpaper_position(IDesktopWallpaper *face, DESKTOP_WALLPAPER_POSITION *position)
{
	WCHAR text[8] = L"";
	DWORD size = sizeof text;
	if (!position)
		return E_POINTER;
	*position = DWPOS_FILL;
	if (!RegGetValueW(HKEY_CURRENT_USER, DESKTOP_KEY, L"TileWallpaper", RRF_RT_REG_SZ, NULL, text, &size) && text[0] == L'1') {
		*position = DWPOS_TILE;
		return S_OK;
	}
	size = sizeof text;
	if (!RegGetValueW(HKEY_CURRENT_USER, DESKTOP_KEY, L"WallpaperStyle", RRF_RT_REG_SZ, NULL, text, &size))
		for (UINT at = 0; at < ARRAYSIZE(styles); ++at)
			if (at != DWPOS_TILE && !lstrcmpW(text, styles[at]))
				*position = (DESKTOP_WALLPAPER_POSITION)at;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE wallpaper_set_show(IDesktopWallpaper *face, IShellItemArray *items) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE wallpaper_show(IDesktopWallpaper *face, IShellItemArray **items) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE wallpaper_set_options(IDesktopWallpaper *face, DESKTOP_SLIDESHOW_OPTIONS options, UINT tick) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE wallpaper_options(IDesktopWallpaper *face, DESKTOP_SLIDESHOW_OPTIONS *options, UINT *tick) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE wallpaper_advance(IDesktopWallpaper *face, LPCWSTR monitor, DESKTOP_SLIDESHOW_DIRECTION direction) { return E_NOTIMPL; }

static HRESULT STDMETHODCALLTYPE wallpaper_state(IDesktopWallpaper *face, DESKTOP_SLIDESHOW_STATE *state)
{
	if (!state)
		return E_POINTER;
	*state = DSS_ENABLED;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE wallpaper_enable(IDesktopWallpaper *face, WINBOOL enable) { return enable ? S_OK : wallpaper_set(face, NULL, L""); }

static const IDesktopWallpaperVtbl wallpaper_methods = {UNKNOWN_METHODS, wallpaper_set, wallpaper_get, wallpaper_monitor, wallpaper_monitors,
	wallpaper_place, wallpaper_set_color, wallpaper_color, wallpaper_set_position, wallpaper_position, wallpaper_set_show, wallpaper_show,
	wallpaper_set_options, wallpaper_options, wallpaper_advance, wallpaper_state, wallpaper_enable};
static const FaceEntry wallpaper_faces[] = {FACE(Small, first, IID_IDesktopWallpaper, wallpaper_methods), NO_FACE};

HRESULT raven_make_wallpaper(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Small), wallpaper_faces, NULL), iid, out);
}

/* ---- the Control Panel ---- */

static HRESULT STDMETHODCALLTYPE panel_open(IOpenControlPanel *face, LPCWSTR name, LPCWSTR page, IUnknown *site)
{
	WCHAR parameters[MAX_PATH] = L"";
	if (name && *name && wnsprintfW(parameters, MAX_PATH, page && *page ? L"/name %ls /page %ls" : L"/name %ls", name, page) < 0)
		return E_INVALIDARG;
	return (INT_PTR)ShellExecuteW(NULL, NULL, L"control.exe", parameters, NULL, SW_SHOWNORMAL) > 32 ? S_OK : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE panel_path(IOpenControlPanel *face, LPCWSTR name, LPWSTR path, UINT capacity)
{
	static const WCHAR all[] = L"::{26EE0668-A00A-44D7-9371-BEB064C98683}\\0";
	if (!path || capacity < ARRAYSIZE(all))
		return E_INVALIDARG;
	/* A single page has no folder of its own to name. */
	if (name && *name)
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	lstrcpyW(path, all);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE panel_view(IOpenControlPanel *face, CPVIEW *view)
{
	if (!view)
		return E_POINTER;
	*view = CPVIEW_CATEGORY;
	return S_OK;
}

static const IOpenControlPanelVtbl panel_methods = {UNKNOWN_METHODS, panel_open, panel_path, panel_view};
static const FaceEntry panel_faces[] = {FACE(Small, first, IID_IOpenControlPanel, panel_methods), NO_FACE};

HRESULT raven_make_open_control_panel(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Small), panel_faces, NULL), iid, out);
}

/* ---- a notification with a call that lasts as long as it ---- */

#define WM_NOTICE (WM_APP + 1)

typedef struct {
	Object object;
	Face face;
	NOTIFYICONDATAW icon;
	DWORD shown_for, pause;
	UINT again;
	IUserNotificationCallback *listener;
	HRESULT result;
	BOOL over;
} Notice;

static HRESULT STDMETHODCALLTYPE notice_info(IUserNotification2 *face, LPCWSTR title, LPCWSTR text, DWORD flags)
{
	Notice *const self = OBJECT_OF(Notice, face);
	lstrcpynW(self->icon.szInfoTitle, title ? title : L"", ARRAYSIZE(self->icon.szInfoTitle));
	lstrcpynW(self->icon.szInfo, text ? text : L"", ARRAYSIZE(self->icon.szInfo));
	self->icon.dwInfoFlags = flags;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE notice_retry(IUserNotification2 *face, DWORD shown_for, DWORD pause, UINT again)
{
	Notice *const self = OBJECT_OF(Notice, face);
	self->shown_for = shown_for;
	self->pause = pause;
	self->again = again;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE notice_icon(IUserNotification2 *face, HICON icon, LPCWSTR tip)
{
	Notice *const self = OBJECT_OF(Notice, face);
	self->icon.hIcon = icon;
	lstrcpynW(self->icon.szTip, tip ? tip : L"", ARRAYSIZE(self->icon.szTip));
	return S_OK;
}

static LRESULT CALLBACK notice_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	Notice *const self = (Notice *)GetWindowLongPtrW(window, GWLP_USERDATA);
	POINT point;
	if (message != WM_NOTICE || !self)
		return DefWindowProcW(window, message, wparam, lparam);
	GetCursorPos(&point);
	switch (LOWORD(lparam)) {
	case NIN_BALLOONUSERCLICK:
		if (self->listener && FAILED(IUserNotificationCallback_OnBalloonUserClick(self->listener, &point)))
			break;
		self->result = S_OK;
		self->over = TRUE;
		break;
	case WM_LBUTTONUP:
		if (self->listener && FAILED(IUserNotificationCallback_OnLeftClick(self->listener, &point)))
			break;
		self->result = S_OK;
		self->over = TRUE;
		break;
	case WM_RBUTTONUP:
		if (self->listener)
			IUserNotificationCallback_OnContextMenu(self->listener, &point);
		break;
	case NIN_BALLOONTIMEOUT:
		self->result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
		self->over = TRUE;
		break;
	default:
		break;
	}
	return 0;
}

static HRESULT STDMETHODCALLTYPE notice_show(IUserNotification2 *face, IQueryContinue *query, DWORD interval, IUserNotificationCallback *listener)
{
	Notice *const self = OBJECT_OF(Notice, face);
	const WNDCLASSW class = {0, notice_proc, 0, 0, GetModuleHandleW(NULL), NULL, NULL, NULL, NULL, L"RavenUserNotification"};
	const DWORD whole = (self->shown_for + self->pause) * (self->again + 1), started = GetTickCount();
	MSG message;
	RegisterClassW(&class);
	const HWND window = CreateWindowExW(0, class.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, class.hInstance, NULL);
	if (!window)
		return HRESULT_FROM_WIN32(GetLastError());
	SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)self);
	self->icon.cbSize = sizeof self->icon;
	self->icon.hWnd = window;
	self->icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_INFO;
	self->icon.uCallbackMessage = WM_NOTICE;
	self->icon.uTimeout = self->shown_for;
	if (!self->icon.hIcon)
		self->icon.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
	self->listener = listener;
	self->over = FALSE;
	self->result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
	Shell_NotifyIconW(NIM_ADD, &self->icon);
	while (!self->over && GetTickCount() - started < whole) {
		if (query && IQueryContinue_QueryContinue(query) != S_OK) {
			self->result = S_FALSE;
			break;
		}
		MsgWaitForMultipleObjects(0, NULL, FALSE, interval ? min(interval, 500) : 500, QS_ALLINPUT);
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	}
	Shell_NotifyIconW(NIM_DELETE, &self->icon);
	DestroyWindow(window);
	self->listener = NULL;
	return self->result;
}

static HRESULT STDMETHODCALLTYPE notice_sound(IUserNotification2 *face, LPCWSTR name) { return MessageBeep(MB_ICONASTERISK) ? S_OK : E_FAIL; }

static const IUserNotification2Vtbl notice_methods = {UNKNOWN_METHODS, notice_info, notice_retry, notice_icon, notice_show, notice_sound};
static const FaceEntry notice_faces[] = {FACE(Notice, face, IID_IUserNotification2, notice_methods), NO_FACE};

/* The older interface shows without anybody who hears, and has its sound where the callback stands. */
static HRESULT STDMETHODCALLTYPE older_show(IUserNotification *face, IQueryContinue *query, DWORD interval)
{
	return notice_show((IUserNotification2 *)face, query, interval, NULL);
}

static const IUserNotificationVtbl older_methods = {UNKNOWN_METHODS, (void *)notice_info, (void *)notice_retry, (void *)notice_icon, older_show,
	(void *)notice_sound};
static const FaceEntry older_faces[] = {FACE(Notice, face, IID_IUserNotification, older_methods), NO_FACE};

HRESULT raven_make_notification(REFIID iid, void **out)
{
	Notice *const self = raven_new_object(sizeof *self, IsEqualIID(iid, &IID_IUserNotification2) ? notice_faces : older_faces, NULL);
	if (self)
		self->shown_for = 10000;
	return raven_hand_out(self, iid, out);
}
