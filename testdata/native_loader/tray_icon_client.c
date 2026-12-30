/* An icon in the notification area, driven by scripts/native-tray.py, which plays the desktop's tray: a click, a menu whose entry is
   chosen, one closed without a choice, a double click, then the icon goes away. The exit code names the first check that failed. */
#include <windows.h>
#include <shellapi.h>

#define CALLED (WM_APP + 1)

static NOTIFYICONDATAW icon = {sizeof icon};
static UINT heard[16], places[16];
static int count, filled;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == CALLED && HIWORD(lparam) == icon.uID && count < 16) {
		places[count] = (UINT)wparam;
		heard[count++] = LOWORD(lparam);
		return 0;
	}
	if (message == WM_INITMENUPOPUP)
		filled++;
	return DefWindowProcW(window, message, wparam, lparam);
}

/* Waits until the icon told as much as expected; whether all it told is what was expected, in order. */
static int hears(const UINT *expected, int length)
{
	DWORD start = GetTickCount();
	MSG message;
	int index;
	count = 0;
	while (count < length && GetTickCount() - start < 15000) {
		MsgWaitForMultipleObjects(0, NULL, FALSE, 100, QS_ALLINPUT);
		while (count < length && PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
	}
	for (index = 0; index < length; index++)
		if (heard[index] != expected[index])
			return 0;
	return count == length;
}

static BOOL tell(const WCHAR *tip)
{
	icon.uFlags = NIF_TIP;
	lstrcpyW(icon.szTip, tip);
	return Shell_NotifyIconW(NIM_MODIFY, &icon);
}

/* Red on the left half, see-through on the right. */
static HICON picture(void)
{
	static BYTE mask[32], colors[16 * 16 * 4];
	int index;
	for (index = 0; index < 32; index++)
		mask[index] = index & 1 ? 0xff : 0;
	for (index = 0; index < 256; index++)
		if (index % 16 < 8)
			colors[index * 4 + 2] = 0xff;
	return CreateIcon(NULL, 16, 16, 1, 32, mask, colors);
}

int raven_entry(void)
{
	static const UINT click[] = {WM_LBUTTONDOWN, WM_LBUTTONUP, NIN_SELECT}, menu_click[] = {WM_RBUTTONDOWN, WM_RBUTTONUP, WM_CONTEXTMENU},
		twice[] = {WM_LBUTTONDOWN, WM_LBUTTONUP, NIN_SELECT, WM_LBUTTONDBLCLK, WM_LBUTTONUP, NIN_SELECT};
	WNDCLASSW type = {0};
	HMENU menu = CreatePopupMenu(), more = CreatePopupMenu();
	HWND window;
	type.lpfnWndProc = procedure;
	type.hInstance = GetModuleHandleW(NULL);
	type.lpszClassName = L"Tray";
	RegisterClassW(&type);
	window = CreateWindowExW(0, L"Tray", NULL, WS_OVERLAPPED, 0, 0, 100, 100, NULL, NULL, type.hInstance, NULL);
	AppendMenuW(menu, MF_STRING, 5, L"&Open_it\tCtrl+O");
	AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
	AppendMenuW(menu, MF_STRING | MF_CHECKED, 6, L"Quiet && calm");
	AppendMenuW(menu, MF_STRING | MF_GRAYED, 7, L"Not now");
	AppendMenuW(menu, MF_POPUP, (UINT_PTR)more, L"More");
	AppendMenuW(more, MF_STRING, 8, L"Deep");
	icon.hWnd = window;
	icon.uID = 9;
	if (tell(L"too early") || Shell_NotifyIconW(NIM_DELETE, &icon))
		return 1;
	icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
	icon.uCallbackMessage = CALLED;
	icon.hIcon = picture();
	lstrcpyW(icon.szTip, L"Raven tray");
	if (!icon.hIcon || !Shell_NotifyIconW(NIM_ADD, &icon) || Shell_NotifyIconW(NIM_ADD, &icon))
		return 2;
	icon.uVersion = NOTIFYICON_VERSION_4;
	if (!Shell_NotifyIconW(NIM_SETVERSION, &icon))
		return 3;
	if (!hears(click, 3) || places[2] != MAKELONG(10, 20))
		return 4;
	if (!tell(L"clicked"))
		return 5;
	if (!hears(menu_click, 3))
		return 6;
	if (TrackPopupMenu(menu, TPM_RETURNCMD, 0, 0, 0, window, NULL) != 8 || filled != 2)
		return 7;
	if (!tell(L"chosen"))
		return 8;
	if (!hears(menu_click, 3))
		return 9;
	if (TrackPopupMenu(menu, TPM_RETURNCMD, 0, 0, 0, window, NULL))
		return 10;
	if (!tell(L"closed"))
		return 11;
	if (!hears(twice, 6))
		return 12;
	icon.uFlags = NIF_STATE;
	icon.dwState = icon.dwStateMask = NIS_HIDDEN;
	if (!Shell_NotifyIconW(NIM_MODIFY, &icon))
		return 13;
	Sleep(1000);
	return Shell_NotifyIconW(NIM_DELETE, &icon) ? 0 : 14;
}
