// A window keeps the foreground, the activation and the focus while it is resized: a resize replaces the surface the window draws on, but
// the window stays where it was in the desktop. Direct3D swap chains resize their window when they leave full screen mode, and DXVK takes a
// window that is no longer the foreground one for a covered window.
#include <windows.h>

static int holds(HWND window)
{
	return GetForegroundWindow() == window && GetActiveWindow() == window && GetFocus() == window;
}

// The window draws on a surface of its outer size, so GetDC gives it one before it is resized.
static void draw(HWND window)
{
	HDC dc = GetDC(window);
	if (dc)
		ReleaseDC(window, dc);
}

int raven_entry(void)
{
	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSW definition = {0};
	definition.lpfnWndProc = DefWindowProcW;
	definition.hInstance = instance;
	definition.lpszClassName = L"RavenForegroundResize";
	if (!RegisterClassW(&definition))
		return 1;
	HWND window = CreateWindowExW(0, definition.lpszClassName, L"resized", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 30, 160, 120, NULL, NULL,
		instance, NULL);
	if (!window)
		return 2;
	SetForegroundWindow(window);
	SetFocus(window);
	draw(window);
	if (!holds(window))
		return 3;
	if (!SetWindowPos(window, NULL, 0, 0, 320, 240, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE))
		return 4;
	draw(window);
	if (!holds(window))
		return 5;
	if (!MoveWindow(window, 40, 50, 200, 150, TRUE))
		return 6;
	if (!holds(window))
		return 7;
	if (!DestroyWindow(window))
		return 8;
	if (GetForegroundWindow() || GetActiveWindow() || GetFocus())
		return 9;
	if (!UnregisterClassW(definition.lpszClassName, instance))
		return 10;
	return 0;
}
