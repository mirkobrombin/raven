/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Windows printed, asked after and spoken to all at once, what menus and accelerators remember, and the mouse as a pointer. The exit code
 * names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0a00
#define _WIN32_WINNT 0x0a00
#include <windows.h>

static const COLORREF red = RGB(255, 0, 0);
static HWND window;
static UINT heard;
static int seen;

static LRESULT CALLBACK procedure(HWND handle, UINT message, WPARAM first, LPARAM second)
{
	if (message == WM_APP) {
		heard = (UINT)first;
		return second;
	}
	return DefWindowProcW(handle, message, first, second);
}

static int pointers(void)
{
	static POINTER_INFO info;
	static POINTER_TOUCH_INFO touch;
	POINTER_INPUT_TYPE type = 0;
	POINT place, moved;
	ULONG flags = 9;
	UINT32 count = 1;
	if (!GetPointerType(1, &type) || type != PT_MOUSE || GetPointerType(77, &type) || GetLastError() != ERROR_INVALID_PARAMETER)
		return 10;
	SetCursorPos(100, 100);
	GetCursorPos(&place);
	mouse_event(MOUSEEVENTF_MOVE, 5, 7, 0, 0);
	if (!GetCursorPos(&moved) || moved.x != place.x + 5 || moved.y != place.y + 7)
		return 11;
	if (!GetPointerInfo(1, &info) || info.pointerId != 1 || info.ptPixelLocation.x != moved.x || info.ptPixelLocationRaw.y != moved.y || info.historyCount != 1)
		return 12;
	if (!GetPointerFrameInfo(1, &count, &info) || count != 1 || GetPointerTouchInfo(1, &touch) || GetLastError() != ERROR_DATATYPE_MISMATCH)
		return 13;
	if (IsTouchWindow(window, &flags) || flags || !RegisterTouchWindow(window, TWF_WANTPALM) || !IsTouchWindow(window, &flags) || flags != TWF_WANTPALM)
		return 14;
	if (!UnregisterTouchWindow(window) || IsTouchWindow(window, NULL) || CloseTouchInputHandle((HTOUCHINPUT)1))
		return 15;
	keybd_event(VK_F9, 0, 0, 0);
	if (!(GetAsyncKeyState(VK_F9) & 0x8000))
		return 16;
	keybd_event(VK_F9, 0, KEYEVENTF_KEYUP, 0);
	return GetAsyncKeyState(VK_F9) & 0x8000 ? 17 : VkKeyScanA('A') != (0x100 | 'A') ? 18 : 0;
}

static int menus(void)
{
	static MENUINFO given = {sizeof given, MIM_BACKGROUND | MIM_MENUDATA | MIM_STYLE | MIM_APPLYTOSUBMENUS, MNS_NOCHECK}, read = {sizeof read};
	static ACCEL keys[2] = {{FCONTROL | FVIRTKEY, 'S', 100}, {FVIRTKEY, VK_F1, 101}}, copies[2];
	const HMENU menu = CreateMenu(), below = CreatePopupMenu();
	AppendMenuW(below, MF_STRING, 7, L"Item");
	AppendMenuW(menu, MF_POPUP, (UINT_PTR)below, L"Menu");
	given.hbrBack = (HBRUSH)GetStockObject(GRAY_BRUSH);
	given.dwMenuData = 1234;
	read.fMask = MIM_BACKGROUND | MIM_MENUDATA | MIM_STYLE | MIM_HELPID;
	if (!SetMenuInfo(menu, &given) || !GetMenuInfo(below, &read) || read.dwMenuData != 1234 || read.dwStyle != MNS_NOCHECK || read.hbrBack != given.hbrBack)
		return 20;
	if (!HiliteMenuItem(window, menu, 0, MF_BYPOSITION | MF_HILITE) || !(GetMenuState(menu, 0, MF_BYPOSITION) & MF_HILITE))
		return 21;
	DestroyMenu(menu);
	if (GetMenuInfo(menu, &read))
		return 22;
	const HACCEL table = CreateAcceleratorTableW(keys, 2);
	if (CopyAcceleratorTableW(table, NULL, 0) != 2 || CopyAcceleratorTableW(table, copies, 2) != 2 || copies[1].key != VK_F1 || copies[0].cmd != 100)
		return 23;
	return DestroyAcceleratorTable(table) ? 0 : 24;
}

static BOOL CALLBACK property(HWND handle, LPWSTR name, HANDLE value, ULONG_PTR parameter)
{
	if (handle == window && parameter == 5 && name[0] == L'R' && ((ULONG_PTR)value == 1 || (ULONG_PTR)value == 2))
		++seen;
	return seen < 2;
}

static BOOL CALLBACK named(LPWSTR name, LPARAM parameter)
{
	if (lstrcmpiW(name, (LPCWSTR)parameter) == 0)
		++seen;
	return TRUE;
}

static int messages(void)
{
	DWORD recipients = BSM_APPLICATIONS;
	DWORD_PTR answer = 0;
	WCHAR text[8];
	SetPropW(window, L"RavenOne", (HANDLE)1);
	SetPropW(window, L"RavenTwo", (HANDLE)2);
	if (EnumPropsExW(window, property, 5) || seen != 2)
		return 30;
	RemovePropW(window, L"RavenOne");
	RemovePropW(window, L"RavenTwo");
	if (EnumPropsExW(window, property, 5) != -1)
		return 31;
	if (BroadcastSystemMessageW(BSF_QUERY, &recipients, WM_APP, 3, BROADCAST_QUERY_DENY) || heard != 3)
		return 32;
	if (BroadcastSystemMessageW(BSF_QUERY, &recipients, WM_APP, 4, TRUE) <= 0 || heard != 4)
		return 33;
	if (!SendMessageTimeoutA(window, WM_SETTEXT, 0, (LPARAM)"caf\xe9", SMTO_NORMAL, 1000, &answer) || GetWindowTextW(window, text, 8) != 4 || text[3] != 0xe9)
		return 34;
	seen = 0;
	if (!EnumWindowStationsW(named, (LPARAM)L"WinSta0") || !EnumDesktopsW(GetProcessWindowStation(), named, (LPARAM)L"Default") || seen != 2)
		return 35;
	return IsHungAppWindow(window) ? 36 : 0;
}

static int printed(void)
{
	static BITMAPINFO info = {{sizeof info.bmiHeader, 60, -60, 1, 32}};
	void *bits;
	const HDC dc = CreateCompatibleDC(NULL);
	const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	SelectObject(dc, bitmap);
	/* Hidden, the window draws itself; shown, its pixels are copied. */
	if (!PrintWindow(window, dc, PW_CLIENTONLY) || GetPixel(dc, 30, 30) != red)
		return 40;
	PatBlt(dc, 0, 0, 60, 60, BLACKNESS);
	ShowWindow(window, SW_SHOWNOACTIVATE);
	UpdateWindow(window);
	if (!PrintWindow(window, dc, 0) || GetPixel(dc, 30, 30) != red || GetPixel(dc, 55, 55))
		return 41;
	if (!ShowWindowAsync(window, SW_HIDE) || IsWindowVisible(window) || PrintWindow((HWND)1, dc, 0))
		return 42;
	return 0;
}

int raven_entry(void)
{
	static WNDCLASSW type = {0, procedure};
	int failed;
	type.lpszClassName = L"RavenWindowQueries";
	type.hbrBackground = CreateSolidBrush(red);
	RegisterClassW(&type);
	window = CreateWindowExW(0, type.lpszClassName, L"", WS_POPUP, 20, 20, 50, 50, NULL, NULL, NULL, NULL);
	if (!window)
		return 1;
	if ((failed = pointers()) || (failed = menus()) || (failed = messages()) || (failed = printed()))
		return failed;
	return 0;
}
