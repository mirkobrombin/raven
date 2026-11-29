// GetWindowInfo gives the same outer rectangle as GetWindowRect, the client area in screen coordinates, the styles, the class atom and
// whether the caption shows the window as active, and fails for a window that does not exist.
#include <windows.h>

static int same(RECT a, RECT b)
{
	return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

int raven_entry(void)
{
	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSW definition = {0};
	definition.lpfnWndProc = DefWindowProcW;
	definition.hInstance = instance;
	definition.lpszClassName = L"RavenWindowInfo";
	ATOM atom = RegisterClassW(&definition);
	if (!atom)
		return 1;
	HWND window = CreateWindowExW(WS_EX_APPWINDOW, definition.lpszClassName, L"info", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 30, 160, 120, NULL,
		NULL, instance, NULL);
	if (!window)
		return 2;
	SetForegroundWindow(window);
	WINDOWINFO info = {sizeof(info)};
	if (!GetWindowInfo(window, &info) || info.cbSize != sizeof(info))
		return 3;
	RECT outer, client;
	GetWindowRect(window, &outer);
	GetClientRect(window, &client);
	MapWindowPoints(window, NULL, (POINT *)&client, 2);
	if (!same(info.rcWindow, outer) || !same(info.rcClient, client))
		return 4;
	if (info.dwStyle != (DWORD)GetWindowLongW(window, GWL_STYLE) || info.dwExStyle != (DWORD)GetWindowLongW(window, GWL_EXSTYLE))
		return 5;
	if (info.atomWindowType != atom || info.dwWindowStatus != WS_ACTIVECAPTION)
		return 6;
	if (info.cxWindowBorders != (UINT)(client.left - outer.left) || info.cyWindowBorders != (UINT)(outer.bottom - client.bottom))
		return 7;
	if (!DestroyWindow(window))
		return 8;
	SetLastError(0);
	if (GetWindowInfo(window, &info) || GetLastError() != ERROR_INVALID_WINDOW_HANDLE)
		return 9;
	if (!UnregisterClassW(definition.lpszClassName, instance))
		return 10;
	return 0;
}
