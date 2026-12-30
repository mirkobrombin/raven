/* On an output of 1400x700 pixels at 175%: a popup that covers it, striped red and black, one pixel each. A program that is aware of the
   scale draws one stripe on each pixel of the output; one that is not sees 800x400 pixels. The exit code names the first check that failed. */
#define _WIN32_WINNT 0x0a00
#include <windows.h>

#ifdef AWARE
enum { WIDTH = 1400, HEIGHT = 700, DOTS = 168 };
#else
enum { WIDTH = 800, HEIGHT = 400, DOTS = 96 };
#endif

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_PAINT) {
		PAINTSTRUCT paint;
		const HDC device = BeginPaint(window, &paint);
		const HBRUSH red = CreateSolidBrush(RGB(255, 0, 0));
		RECT area = {0, 0, WIDTH, HEIGHT};
		FillRect(device, &area, GetStockObject(BLACK_BRUSH));
		for (area.left = 0; area.left < WIDTH; area.left += 2) {
			area.right = area.left + 1;
			FillRect(device, &area, red);
		}
		DeleteObject(red);
		EndPaint(window, &paint);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static void settle(DWORD longest)
{
	const DWORD end = GetTickCount() + longest;
	MSG message;
	while ((LONG)(end - GetTickCount()) > 0) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
	}
}

int raven_entry(void)
{
	static WNDCLASSW definition;
	static const char shown[] = "Output filled\n";
	RECT rect;
	HWND window;
	DWORD written;
#ifdef AWARE
	if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
		return 1;
#endif
	if (GetSystemMetrics(SM_CXSCREEN) != WIDTH || GetSystemMetrics(SM_CYSCREEN) != HEIGHT || GetDpiForSystem() != DOTS)
		return 2;
	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"Scaled output";
	if (!RegisterClassW(&definition))
		return 3;
	window = CreateWindowExW(0, L"Scaled output", L"stripes", WS_POPUP | WS_VISIBLE, 0, 0, WIDTH, HEIGHT, NULL, NULL, NULL, NULL);
	UpdateWindow(window);
	settle(1500);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), shown, sizeof shown - 1, &written, NULL);
	settle(3000);
	/* The compositor's size for the full output is the one the program knows. */
	return GetClientRect(window, &rect) && rect.right == WIDTH && rect.bottom == HEIGHT ? 0 : 4;
}
