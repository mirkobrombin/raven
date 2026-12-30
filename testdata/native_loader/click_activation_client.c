/* What a press of a button asks the window under it before it arrives, and which window becomes active. The exit code names the first
   check that failed. */
#include <windows.h>

static HWND main_window, panel, inner, asked[4], passive;
static LRESULT answer;
static LPARAM about;
static int asks, presses, how;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_MOUSEACTIVATE && asks < 4) {
		asked[asks++] = window;
		about = lparam;
		if ((HWND)wparam != panel && (HWND)wparam != passive)
			about = 0;
		if (window == panel && answer)
			return answer;
	}
	if (message == WM_LBUTTONDOWN)
		presses++;
	if (message == WM_ACTIVATE && LOWORD(wparam))
		how = LOWORD(wparam);
	return DefWindowProcW(window, message, wparam, lparam);
}

static void press(int x, int y)
{
	INPUT input[2] = {{INPUT_MOUSE}, {INPUT_MOUSE}};
	MSG message;
	asks = presses = how = 0;
	SetCursorPos(x, y);
	input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
	input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
	SendInput(2, input, sizeof *input);
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
}

static HWND make(DWORD more, DWORD style, int x, HWND owner)
{
	return CreateWindowExW(more, L"Press", NULL, style, x, 0, 100, 100, owner, NULL, NULL, NULL);
}

int raven_entry(void)
{
	WNDCLASSW type = {0};
	type.lpfnWndProc = procedure;
	type.lpszClassName = L"Press";
	if (!RegisterClassW(&type))
		return 1;
	main_window = make(0, WS_POPUP | WS_VISIBLE, 0, NULL);
	panel = make(0, WS_POPUP, 200, main_window);
	inner = make(0, WS_CHILD | WS_VISIBLE, 50, panel);
	passive = make(WS_EX_NOACTIVATE, WS_POPUP, 400, main_window);
	ShowWindow(panel, SW_SHOWNOACTIVATE);
	ShowWindow(passive, SW_SHOWNOACTIVATE);
	if (GetActiveWindow() != main_window)
		return 2;
	/* The child is asked, asks its parent, and the parent keeps the panel from becoming active. */
	answer = MA_NOACTIVATE;
	press(260, 20);
	if (asks != 2 || asked[0] != inner || asked[1] != panel || about != MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN))
		return 3;
	if (GetActiveWindow() != main_window || presses != 1)
		return 4;
	answer = MA_NOACTIVATEANDEAT;
	press(260, 20);
	if (GetActiveWindow() != main_window || presses)
		return 5;
	/* A window with WS_EX_NOACTIVATE is asked too, and hears of the press without becoming active. */
	press(420, 20);
	if (asks != 1 || asked[0] != passive || GetActiveWindow() != main_window || presses != 1)
		return 6;
	/* Without an answer of its own the panel becomes active. */
	answer = 0;
	press(260, 20);
	if (GetActiveWindow() != panel || GetFocus() != panel || how != WA_CLICKACTIVE || presses != 1)
		return 7;
	SetActiveWindow(main_window);
	answer = MA_ACTIVATEANDEAT;
	press(260, 20);
	if (GetActiveWindow() != panel || presses)
		return 8;
	/* A press on a disabled window asks nobody. */
	SetActiveWindow(main_window);
	EnableWindow(panel, FALSE);
	press(260, 20);
	if (asks || GetActiveWindow() != main_window)
		return 9;
	return 0;
}
