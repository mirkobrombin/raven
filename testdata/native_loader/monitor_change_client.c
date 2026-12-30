/* On a desktop of two monitors: the compositor puts a window on the second one, and a popup that covers the second one is shown full screen
   there. The script plays the desktop and looks at the monitors. The exit code names the first check that failed. */
#include <windows.h>

static BOOL CALLBACK other(HMONITOR monitor, HDC device, RECT *area, LPARAM found)
{
	if (area->left || area->top)
		*(RECT *)found = *area;
	return TRUE;
}

static BOOL wait_for(HWND window, HMONITOR monitor, DWORD longest)
{
	const DWORD end = GetTickCount() + longest;
	MSG message;
	while ((LONG)(end - GetTickCount()) > 0) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		if (monitor && MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == monitor)
			return TRUE;
		MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
	}
	return FALSE;
}

int raven_entry(void)
{
	static WNDCLASSW definition;
	static const char shown[] = "Second monitor filled\n";
	RECT second = {0}, rect;
	HMONITOR monitor;
	HWND window;
	DWORD written;
	if (GetSystemMetrics(SM_CMONITORS) != 2 || !EnumDisplayMonitors(NULL, NULL, other, (LPARAM)&second) || second.left != 1280 || second.top ||
		second.right != 2080 || second.bottom != 600)
		return 1;
	monitor = MonitorFromRect(&second, MONITOR_DEFAULTTONULL);
	definition.lpfnWndProc = DefWindowProcW;
	definition.lpszClassName = L"Monitor change";
	definition.hbrBackground = CreateSolidBrush(RGB(255, 0, 0));
	if (!RegisterClassW(&definition))
		return 2;
	window = CreateWindowExW(0, L"Monitor change", L"beside", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 80, 300, 200, NULL, NULL, NULL, NULL);
	UpdateWindow(window);
	if (!wait_for(window, monitor, 8000))
		return 3;
	if (!GetWindowRect(window, &rect) || rect.left != 1380 || rect.top != 80 || rect.right != 1680 || rect.bottom != 280)
		return 4;
	DestroyWindow(window);
	window = CreateWindowExW(0, L"Monitor change", L"full", WS_POPUP | WS_VISIBLE, second.left, second.top, 800, 600, NULL, NULL, NULL, NULL);
	UpdateWindow(window);
	wait_for(window, NULL, 1500);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), shown, sizeof shown - 1, &written, NULL);
	wait_for(window, NULL, 3000);
	if (MonitorFromWindow(window, MONITOR_DEFAULTTONULL) != monitor || !GetWindowRect(window, &rect) || !EqualRect(&rect, &second))
		return 5;
	return 0;
}
