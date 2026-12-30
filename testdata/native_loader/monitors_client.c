/* Three monitors: the primary one of 1280x720, one of 1920x1080 to its right and one of 800x600 to its left. What a program is told of
   them, and how windows and the pointer behave across them. The exit code names the first check that failed. */
#define _WIN32_WINNT 0x0601
#include <windows.h>

static const RECT expected[3] = {{0, 0, 1280, 720}, {1280, 0, 3200, 1080}, {-800, 100, 0, 700}};
static HMONITOR found[4];
static int listed, limit, moves;

static BOOL CALLBACK list(HMONITOR monitor, HDC device, RECT *area, LPARAM data)
{
	if (listed < 4 && (data || EqualRect(area, &expected[listed])))
		found[listed] = monitor;
	return ++listed < limit;
}

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	moves += message == WM_MOVE;
	return DefWindowProcW(window, message, wparam, lparam);
}

static void settle(void)
{
	const DWORD end = GetTickCount() + 400;
	MSG message;
	while ((LONG)(end - GetTickCount()) > 0) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
	}
}

static BOOL placed(HWND window, int left, int top, int right, int bottom)
{
	RECT rect;
	return GetWindowRect(window, &rect) && rect.left == left && rect.top == top && rect.right == right && rect.bottom == bottom;
}

static BOOL put(HWND window, UINT command, int left, int top, int right, int bottom)
{
	const WINDOWPLACEMENT place = {sizeof place, 0, command, {-1, -1}, {-1, -1}, {left, top, right, bottom}};
	return SetWindowPlacement(window, &place);
}

static int displays(void)
{
	static DISPLAY_DEVICEW device;
	static DEVMODEW mode;
	static MONITORINFOEXW info;
	DISPLAYCONFIG_PATH_INFO paths[3];
	DISPLAYCONFIG_MODE_INFO modes[6];
	UINT32 path_count = 3, mode_count = 6;
	info.cbSize = sizeof info;
	device.cb = sizeof device;
	if (!GetMonitorInfoW(found[1], (MONITORINFO *)&info) || !EqualRect(&info.rcMonitor, &expected[1]) || !EqualRect(&info.rcWork, &expected[1]) ||
		info.dwFlags || lstrcmpW(info.szDevice, L"\\\\.\\DISPLAY2"))
		return 10;
	if (!GetMonitorInfoW(found[0], (MONITORINFO *)&info) || info.dwFlags != MONITORINFOF_PRIMARY)
		return 11;
	if (!EnumDisplayDevicesW(NULL, 2, &device, 0) || lstrcmpW(device.DeviceName, L"\\\\.\\DISPLAY3") || (device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE))
		return 12;
	if (EnumDisplayDevicesW(NULL, 3, &device, 0) || !EnumDisplayDevicesW(L"\\\\.\\DISPLAY3", 0, &device, 0) || EnumDisplayDevicesW(L"\\\\.\\DISPLAY4", 0, &device, 0))
		return 13;
	mode.dmSize = sizeof mode;
	if (!EnumDisplaySettingsW(L"\\\\.\\DISPLAY3", ENUM_CURRENT_SETTINGS, &mode) || mode.dmPelsWidth != 800 || mode.dmPelsHeight != 600 ||
		mode.dmPosition.x != -800 || mode.dmPosition.y != 100)
		return 14;
	if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths, &mode_count, modes, NULL) || path_count != 3 || mode_count != 6 ||
		modes[paths[1].sourceInfo.modeInfoIdx].sourceMode.position.x != 1280 || modes[paths[1].sourceInfo.modeInfoIdx].sourceMode.width != 1920)
		return 15;
	return 0;
}

int raven_entry(void)
{
	static WNDCLASSW definition;
	const RECT touched = {1270, 10, 1290, 20}, mostly = {-100, 200, 50, 300};
	const POINT beside = {1500, 900}, below = {100, 900}, left = {-700, 300};
	INPUT input = {INPUT_MOUSE};
	POINT at;
	HWND window;
	int failed;
	if (GetSystemMetrics(SM_CMONITORS) != 3 || GetSystemMetrics(SM_XVIRTUALSCREEN) != -800 || GetSystemMetrics(SM_YVIRTUALSCREEN) ||
		GetSystemMetrics(SM_CXVIRTUALSCREEN) != 4000 || GetSystemMetrics(SM_CYVIRTUALSCREEN) != 1080 || GetSystemMetrics(SM_CXSCREEN) != 1280)
		return 1;
	limit = 4;
	if (!EnumDisplayMonitors(NULL, NULL, list, 0) || listed != 3 || !found[0] || !found[1] || !found[2])
		return 2;
	limit = 1, listed = 0;
	if (EnumDisplayMonitors(NULL, NULL, list, 0) || listed != 1)
		return 3;
	limit = 4, listed = 0;
	if (!EnumDisplayMonitors(NULL, &touched, list, 0) || listed != 2)
		return 4;
	if (MonitorFromPoint(beside, MONITOR_DEFAULTTONULL) != found[1] || MonitorFromPoint(left, MONITOR_DEFAULTTONEAREST) != found[2] ||
		MonitorFromPoint(below, MONITOR_DEFAULTTONULL) || MonitorFromPoint(below, MONITOR_DEFAULTTONEAREST) != found[0] ||
		MonitorFromRect(&mostly, MONITOR_DEFAULTTONULL) != found[2])
		return 5;
	if ((failed = displays()))
		return failed;
	/* The pointer reaches every monitor, and an absolute place is on the primary one unless all of them are meant. */
	if (!SetCursorPos(2000, 1000) || !GetCursorPos(&at) || at.x != 2000 || at.y != 1000)
		return 20;
	input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
	input.mi.dx = input.mi.dy = 32768;
	if (SendInput(1, &input, sizeof input) != 1 || !GetCursorPos(&at) || at.x != 640 || at.y != 360)
		return 21;
	input.mi.dwFlags |= MOUSEEVENTF_VIRTUALDESK;
	if (SendInput(1, &input, sizeof input) != 1 || !GetCursorPos(&at) || at.x != 1200 || at.y != 540)
		return 22;
	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"Monitors";
	definition.hbrBackground = GetStockObject(BLACK_BRUSH);
	if (!RegisterClassW(&definition))
		return 30;
	/* The host shows this window on the second monitor, and it keeps its place there. */
	window = CreateWindowExW(0, L"Monitors", L"moved", WS_POPUP | WS_VISIBLE, 100, 50, 300, 200, NULL, NULL, NULL, NULL);
	UpdateWindow(window);
	settle();
	if (!placed(window, 1380, 50, 1680, 250) || !moves || MonitorFromWindow(window, MONITOR_DEFAULTTONULL) != found[1])
		return 31;
	/* It is maximized on the monitor it is on, and goes back there. */
	ShowWindow(window, SW_MAXIMIZE);
	if (!placed(window, 1280, 0, 3200, 1080))
		return 32;
	ShowWindow(window, SW_RESTORE);
	if (!placed(window, 1380, 50, 1680, 250))
		return 33;
	/* A saved place off every monitor, as one of a monitor since taken away, becomes one on the nearest. */
	if (!put(window, SW_SHOWNORMAL, 5000, 300, 5300, 500) || !placed(window, 2900, 300, 3200, 500))
		return 34;
	if (!put(window, SW_SHOWNORMAL, 100, -900, 400, -700) || !placed(window, 100, 0, 400, 200))
		return 35;
	/* One saved maximized is maximized on the monitor of its place. */
	if (!put(window, SW_SHOWMAXIMIZED, -700, 200, -400, 400) || !placed(window, -800, 100, 0, 700))
		return 36;
	ShowWindow(window, SW_RESTORE);
	if (!placed(window, -700, 200, -400, 400))
		return 37;
	/* The host is asked to fill the third monitor with a window that covers it. */
	window = CreateWindowExW(0, L"Monitors", L"full", WS_POPUP | WS_VISIBLE, -800, 100, 800, 600, NULL, NULL, NULL, NULL);
	UpdateWindow(window);
	settle();
	return 0;
}
