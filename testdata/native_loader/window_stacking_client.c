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

static int succession(void)
{
	HWND first = make(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL), second, tool, popup;
	if (GetActiveWindow() != first)
		return 20;
	tool = make(WS_EX_TOOLWINDOW, WS_POPUP, NULL);
	ShowWindow(tool, SW_SHOWNOACTIVATE);
	second = make(0, WS_OVERLAPPEDWINDOW, NULL);
	ShowWindow(second, SW_SHOWNOACTIVATE);
	if (GetActiveWindow() != first)
		return 21;
	/* A window shown as it is created becomes active, and leaves to the one that was active before it, not to the highest one. */
	popup = make(0, WS_POPUP | WS_VISIBLE, NULL);
	if (GetActiveWindow() != popup)
		return 22;
	DestroyWindow(popup);
	if (GetActiveWindow() != first || GetFocus() != first)
		return 23;
	popup = make(WS_EX_NOACTIVATE, WS_POPUP | WS_VISIBLE, NULL);
	if (GetActiveWindow() != first)
		return 24;
	/* Its owner comes before the one that was active. */
	DestroyWindow(popup);
	popup = make(0, WS_POPUP, second);
	ShowWindow(popup, SW_SHOW);
	ShowWindow(popup, SW_HIDE);
	if (GetActiveWindow() != second)
		return 25;
	DestroyWindow(second);
	DestroyWindow(tool);
	DestroyWindow(first);
	return 0;
}

static INT_PTR CALLBACK procedure(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	return FALSE;
}

/* The template says where the corner of the dialog's window is, caption included. */
static int dialog_place(void)
{
	static const struct {
		DLGTEMPLATE template;
		WORD menu, type, title;
	} box = {{WS_POPUP | WS_CAPTION, 0, 0, 12, 16, 80, 40}, 0, 0, 0};
	HWND owner = make(0, WS_OVERLAPPEDWINDOW, NULL), dialog = CreateDialogIndirectParamW(GetModuleHandleW(NULL), &box.template, owner, procedure, 0);
	RECT units = {12, 16, 0, 0}, frame;
	POINT corner = {0, 0};
	if (!dialog || !MapDialogRect(dialog, &units) || !GetWindowRect(dialog, &frame) || !ClientToScreen(owner, &corner))
		return 30;
	if (frame.left != corner.x + units.left || frame.top != corner.y + units.top)
		return 31;
	DestroyWindow(owner);
	return 0;
}

int raven_entry(void)
{
	WNDCLASSW type = {0};
	int failed;
	type.lpfnWndProc = DefWindowProcW;
	type.lpszClassName = L"Stacking";
	if (!RegisterClassW(&type))
		return 40;
	if ((failed = stacking()) || (failed = succession()))
		return failed;
	return dialog_place();
}
