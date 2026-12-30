// The keys that lead to a menu and through it, as DefWindowProc takes them: ALT and F10 by themselves, however long ALT is held, but not
// after a click nor while the mouse is captured; then the arrows and ENTER. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static int entered, left, asked, closed, chosen;
static LPARAM asked_at;
static HWND window;

static LRESULT CALLBACK procedure(HWND target, UINT message, WPARAM wparam, LPARAM lparam)
{
	entered += message == WM_ENTERMENULOOP;
	left += message == WM_EXITMENULOOP;
	if (message == WM_COMMAND)
		chosen = LOWORD(wparam);
	if (message == WM_CONTEXTMENU) {
		++asked;
		asked_at = lparam;
	}
	if (message == WM_SYSCOMMAND && (wparam & 0xfff0) == SC_CLOSE) {
		++closed;
		return 0;
	}
	return DefWindowProcW(target, message, wparam, lparam);
}

static void pump(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
}

static void turn(WORD key, DWORD flags)
{
	INPUT input = {INPUT_KEYBOARD};
	input.ki.wVk = key;
	input.ki.dwFlags = flags;
	SendInput(1, &input, sizeof(input));
	pump();
}

static void tap(WORD key)
{
	turn(key, 0);
	turn(key, KEYEVENTF_KEYUP);
}

static BOOL in_menu(void)
{
	GUITHREADINFO info = {sizeof(info)};
	return GetGUIThreadInfo(GetCurrentThreadId(), &info) && (info.flags & GUI_INMENUMODE) && info.hwndMenuOwner == window;
}

static int check_entering(void)
{
	tap(VK_MENU);
	if (entered != 1 || !in_menu())
		return 3;
	tap(VK_ESCAPE);
	if (left != 1 || in_menu())
		return 4;
	// Two repeats of a held ALT are no presses of their own.
	turn(VK_MENU, 0);
	turn(VK_MENU, 0);
	turn(VK_MENU, 0);
	turn(VK_MENU, KEYEVENTF_KEYUP);
	if (entered != 2)
		return 5;
	// ALT leaves the menu as well, and the next one enters it again.
	tap(VK_MENU);
	if (left != 2 || entered != 2 || in_menu())
		return 6;
	tap(VK_F10);
	tap(VK_F10);
	if (entered != 3 || left != 3)
		return 7;
	turn(VK_MENU, 0);
	PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
	turn(VK_MENU, KEYEVENTF_KEYUP);
	if (entered != 3)
		return 8;
	SetCapture(window);
	tap(VK_MENU);
	const BOOL kept = GetCapture() == window;
	ReleaseCapture();
	return entered != 3 || !kept ? 9 : 0;
}

int raven_entry(void)
{
	WNDCLASSW definition = {0};
	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"raven.menu.keys";
	if (!RegisterClassW(&definition))
		return 1;
	HMENU bar = CreateMenu(), file = CreatePopupMenu(), edit = CreatePopupMenu();
	AppendMenuW(file, MF_STRING, 100, L"&New");
	AppendMenuW(edit, MF_STRING, 200, L"&Undo");
	AppendMenuW(edit, MF_STRING, 201, L"&Redo");
	AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, L"&File");
	AppendMenuW(bar, MF_POPUP, (UINT_PTR)edit, L"&Edit");
	window = CreateWindowExW(0, definition.lpszClassName, L"menu keys", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 150, NULL, bar, NULL, NULL);
	SetFocus(window);
	pump();
	if (GetFocus() != window)
		return 2;
	const int failed = check_entering();
	if (failed)
		return failed;

	// Nothing drops down until the arrow asks for it; what drops down has its first item highlighted.
	tap(VK_MENU);
	tap(VK_RIGHT);
	tap(VK_DOWN);
	tap(VK_DOWN);
	tap(VK_RETURN);
	if (chosen != 201 || in_menu())
		return 10;
	tap(VK_MENU);
	tap('E');
	tap('U');
	if (chosen != 200)
		return 11;

	// ESC takes the drop-down away and stays on the bar, from where the arrows go on; one more leaves the menu.
	const int ends = left;
	tap(VK_MENU);
	tap(VK_DOWN);
	tap(VK_ESCAPE);
	if (left != ends || !in_menu())
		return 15;
	tap(VK_RIGHT);
	tap(VK_DOWN);
	tap(VK_ESCAPE);
	tap(VK_ESCAPE);
	if (left != ends + 1 || in_menu())
		return 16;

	turn(VK_SHIFT, 0);
	tap(VK_F10);
	turn(VK_SHIFT, KEYEVENTF_KEYUP);
	if (asked != 1 || asked_at != -1 || in_menu())
		return 12;
	tap(VK_APPS);
	if (asked != 2 || asked_at != -1)
		return 13;
	const int before = entered;
	turn(VK_MENU, 0);
	tap(VK_F4);
	turn(VK_MENU, KEYEVENTF_KEYUP);
	if (closed != 1 || entered != before)
		return 14;
	DestroyWindow(window);
	return 0;
}
