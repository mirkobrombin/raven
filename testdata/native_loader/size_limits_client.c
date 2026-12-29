#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// The sizes a window may take. A window is asked for them (WM_GETMINMAXINFO) before WM_NCCREATE; one that says nothing is at most as large
// as SM_CXMAXTRACK and SM_CYMAXTRACK when it is created, a popup without a sizing border of any size. A window that says 320 by 240 and at
// most 700 across keeps to them when it is created, when the program sizes it and when the host does, which the test then has it close.
static BOOL own, asked, late;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_GETMINMAXINFO) {
		MINMAXINFO *info = (MINMAXINFO *)lparam;
		asked = TRUE;
		if (own) {
			info->ptMinTrackSize.x = 320;
			info->ptMinTrackSize.y = 240;
			info->ptMaxTrackSize.x = 700;
		}
		return 0;
	}
	if (message == WM_NCCREATE && !asked)
		late = TRUE;
	if (message == WM_CLOSE) {
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static BOOL sized(HWND window, int width, int height)
{
	RECT rect;
	return GetWindowRect(window, &rect) && rect.right - rect.left == width && rect.bottom - rect.top == height;
}

static HWND make(DWORD style, int width, int height)
{
	return CreateWindowExW(0, L"raven.size.limits", L"limits", style, 0, 0, width, height, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

int raven_entry(void)
{
	WNDCLASSW definition = {0};
	MSG message;
	HWND window;
	definition.lpfnWndProc = procedure;
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpszClassName = L"raven.size.limits";
	if (!RegisterClassW(&definition))
		return 1;
	window = make(WS_OVERLAPPEDWINDOW, 3000, 2000);
	if (!window || late)
		return 2;
	if (!sized(window, GetSystemMetrics(SM_CXMAXTRACK), GetSystemMetrics(SM_CYMAXTRACK)))
		return 3;
	DestroyWindow(window);
	window = make(WS_POPUP, 3000, 2000);
	if (!window || !sized(window, 3000, 2000))
		return 4;
	DestroyWindow(window);
	own = TRUE;
	window = make(WS_OVERLAPPEDWINDOW, 100, 100);
	if (!window || !sized(window, 320, 240))
		return 5;
	if (!SetWindowPos(window, NULL, 0, 0, 900, 300, SWP_NOMOVE | SWP_NOZORDER) || !sized(window, 700, 300))
		return 6;
	ShowWindow(window, SW_SHOWNORMAL);
	UpdateWindow(window);
	while (GetMessageW(&message, NULL, 0, 0) > 0)
		DispatchMessageW(&message);
	return sized(window, 320, 240) ? 0 : 7;
}
