/* A program that draws for each monitor, on one of 1280x720 pixels at 100% and one of 1400x700 pixels at 175% to its right. The desktop
   puts its window on the second one, which it must hear of. The exit code names the first check that failed. */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <shellscalingapi.h>

static const RECT second = {1280, 0, 2680, 700};
static UINT told[8];
static int count;
static WPARAM resolution;
static RECT offered;
static SIZE asked;

static void note(UINT message)
{
	if (count < 8)
		told[count++] = message;
}

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message) {
	case WM_GETDPISCALEDSIZE:
		note(message);
		asked = *(SIZE *)lparam;
		return FALSE;
	case WM_DPICHANGED_BEFOREPARENT:
	case WM_DPICHANGED_AFTERPARENT:
		note(message);
		return 0;
	case WM_DPICHANGED:
		note(message);
		resolution = wparam;
		offered = *(RECT *)lparam;
		SetWindowPos(window, NULL, offered.left, offered.top, offered.right - offered.left, offered.bottom - offered.top, SWP_NOZORDER | SWP_NOACTIVATE);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static BOOL wait_for(int messages, DWORD longest)
{
	const DWORD end = GetTickCount() + longest;
	MSG message;
	while ((LONG)(end - GetTickCount()) > 0) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		if (messages && count >= messages)
			return TRUE;
		MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
	}
	return FALSE;
}

static BOOL is(const RECT *rect, int left, int top, int right, int bottom)
{
	return rect->left == left && rect->top == top && rect->right == right && rect->bottom == bottom;
}

static HRESULT scale_of(HMONITOR monitor, UINT *dpi)
{
	HRESULT (WINAPI *get)(HMONITOR, MONITOR_DPI_TYPE, UINT *, UINT *) =
		(void *)GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor");
	UINT down;
	return get ? get(monitor, MDT_EFFECTIVE_DPI, dpi, &down) : E_NOTIMPL;
}

int raven_entry(void)
{
	static WNDCLASSW definition;
	static MONITORINFO info;
	const HMONITOR primary = MonitorFromPoint((POINT){10, 10}, MONITOR_DEFAULTTONULL);
	HMONITOR other;
	HWND window, child;
	RECT rect;
	UINT dpi = 0;
	if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
		return 1;
	info.cbSize = sizeof info;
	other = MonitorFromPoint((POINT){2000, 100}, MONITOR_DEFAULTTONULL);
	if (!other || other == primary || !GetMonitorInfoW(other, &info) || !EqualRect(&info.rcMonitor, &second))
		return 2;
	if (FAILED(scale_of(primary, &dpi)) || dpi != 96 || FAILED(scale_of(other, &dpi)) || dpi != 168 || GetDpiForSystem() != 96)
		return 3;
	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"Mixed scales";
	if (!RegisterClassW(&definition))
		return 4;
	window = CreateWindowExW(0, L"Mixed scales", L"beside", WS_OVERLAPPEDWINDOW, 100, 80, 400, 200, NULL, NULL, NULL, NULL);
	child = CreateWindowExW(0, L"Mixed scales", L"child", WS_CHILD | WS_VISIBLE, 10, 10, 50, 20, window, NULL, NULL, NULL);
	if (GetDpiForWindow(window) != 96)
		return 5;
	ShowWindow(window, SW_SHOW);
	UpdateWindow(window);
	if (!wait_for(4, 8000))
		return 6;
	return 0;
}
