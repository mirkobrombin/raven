/* Which windows lie above which, and which one becomes active when one goes away. The exit code names the first check that failed. */
#include <windows.h>

static HWND make(DWORD more, DWORD style, HWND owner)
{
	return CreateWindowExW(more, L"Stacking", NULL, style, 10, 10, 200, 150, owner, NULL, NULL, NULL);
}

static BOOL over(HWND high, HWND low)
{
	while (high && high != low)
		high = GetWindow(high, GW_HWNDNEXT);
	return high != NULL;
}

static BOOL topmost(HWND window)
{
	return (GetWindowLongW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

static BOOL put(HWND window, HWND after)
{
	return SetWindowPos(window, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static int stacking(void)
{
	HWND first = make(0, WS_OVERLAPPEDWINDOW, NULL), second = make(0, WS_OVERLAPPEDWINDOW, NULL), owned = make(0, WS_POPUP, first), high;
	if (!over(owned, second) || !over(second, first))
		return 1;
	/* What it owns becomes topmost with a window, and stays above it. */
	if (!put(first, HWND_TOPMOST) || !topmost(first) || !topmost(owned) || !over(owned, first) || !over(first, second))
		return 2;
	if (!put(second, HWND_TOP) || topmost(second) || !over(first, second))
		return 3;
	high = make(WS_EX_TOPMOST, WS_POPUP, NULL);
	if (!topmost(high) || !over(high, first))
		return 4;
	if (!put(first, HWND_NOTOPMOST) || topmost(first) || topmost(owned) || !over(owned, first) || !over(first, second) || !over(high, owned))
		return 5;
	/* A window that is not topmost stays where it is. */
	if (!put(second, HWND_NOTOPMOST) || !over(first, second))
		return 6;
	/* The owner of a window that becomes topmost does not. */
	if (!put(owned, HWND_TOPMOST) || !topmost(owned) || topmost(first))
		return 7;
	if (!put(owned, HWND_NOTOPMOST) || topmost(owned) || !over(owned, first))
		return 8;
	/* Nor does a window become topmost through its style. */
	SetWindowLongW(first, GWL_EXSTYLE, GetWindowLongW(first, GWL_EXSTYLE) | WS_EX_TOPMOST);
	if (topmost(first))
		return 9;
	/* At the bottom no window is topmost. */
	if (!put(high, HWND_BOTTOM) || topmost(high) || !over(second, high))
		return 10;
	if (!put(high, first) || !over(first, high) || !over(high, second))
		return 11;
	DestroyWindow(high);
	DestroyWindow(first);
	DestroyWindow(second);
	return IsWindow(owned) ? 12 : 0;
}

int raven_entry(void)
{
	WNDCLASSW type = {0};
	type.lpfnWndProc = DefWindowProcW;
	type.lpszClassName = L"Stacking";
	if (!RegisterClassW(&type))
		return 40;
	return stacking();
}
