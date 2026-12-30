// A window of one process inside a window of another, as a page engine's view lies in the window of the program that started it. The
// program starts itself again with its window's handle; the second process makes a child there and paints it, and the first sees the
// child's pixels in its own frame, sends it the pointer and the keyboard, uses its menu, moves it, and takes it along when its window goes.
// Returns the number of the first check that failed, those of the second process above 100.

#include <windows.h>

static const wchar_t outer_class[] = L"RavenOuterWindow", guest_class[] = L"RavenGuestWindow";
static HWND outer, guest;
static int pressed, typed, pressed_x, pressed_y, lost, opened, chosen;
static COLORREF color = RGB(0, 200, 0);

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	PAINTSTRUCT paint;
	HBRUSH brush;
	HMENU menu;
	POINT at = {30, 20};
	switch (message) {
	case WM_PAINT:
		BeginPaint(window, &paint);
		brush = CreateSolidBrush(window == outer ? RGB(200, 0, 0) : color);
		FillRect(paint.hdc, &paint.rcPaint, brush);
		DeleteObject(brush);
		EndPaint(window, &paint);
		return 0;
	case WM_LBUTTONDOWN:
		++pressed;
		pressed_x = (short)LOWORD(lparam);
		pressed_y = (short)HIWORD(lparam);
		SetFocus(window);
		return 0;
	case WM_KEYDOWN:
		typed = (int)wparam;
		return 0;
	case WM_DESTROY:
		if (window == guest)
			PostQuitMessage(0);
		return 0;
	case WM_KILLFOCUS:
		lost = 1;
		break;
	case WM_APP + 1: return pressed;
	case WM_APP + 2: return pressed_x << 16 | pressed_y;
	case WM_APP + 3: return typed;
	case WM_APP + 4:
		color = RGB(0, 0, 200);
		InvalidateRect(window, NULL, FALSE);
		return 1;
	case WM_APP + 5:
		opened = 0;
		chosen = -1;
		PostMessageW(window, WM_APP + 6, 0, 0);
		return 1;
	case WM_APP + 6:
		menu = CreatePopupMenu();
		AppendMenuW(menu, MF_STRING, 11, L"First");
		AppendMenuW(menu, MF_STRING, 12, L"Second");
		ClientToScreen(window, &at);
		chosen = TrackPopupMenu(menu, TPM_RETURNCMD, at.x, at.y, 0, window, NULL);
		DestroyMenu(menu);
		return 0;
	case WM_INITMENUPOPUP:
		opened = 1;
		return 0;
	case WM_APP + 7: return opened;
	case WM_APP + 8: return chosen;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static void pump(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	Sleep(2);
}

/* The second process: a child at 20, 10 of the first one's window, until it is destroyed with it. */
static int run_guest(HWND parent)
{
	RECT place, client;
	POINT corner = {0, 0};
	MSG message;
	if (!IsWindow(parent))
		return 101;
	guest = CreateWindowExW(0, guest_class, L"Guest", WS_CHILD, 20, 10, 60, 40, parent, (HMENU)7, GetModuleHandleW(NULL), NULL);
	if (!guest)
		return 102;
	if (GetParent(guest) != parent || GetAncestor(guest, GA_ROOT) != parent || !IsChild(parent, guest))
		return 103;
	ClientToScreen(parent, &corner);
	GetWindowRect(guest, &place);
	if (place.left != corner.x + 20 || place.top != corner.y + 10 || place.right - place.left != 60 || corner.x < 50)
		return 104;
	GetClientRect(parent, &client);
	if (client.right != 200 || client.bottom != 100)
		return 105;
	ShowWindow(guest, SW_SHOW);
	while (IsWindow(guest) && GetMessageW(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	return IsWindow(guest) ? 106 : 0;
}

static COLORREF shown(int x, int y)
{
	HDC dc = GetDC(outer);
	const COLORREF pixel = GetPixel(dc, x, y);
	ReleaseDC(outer, dc);
	return pixel;
}

static int wait_color(int x, int y, COLORREF wanted)
{
	int rounds;
	for (rounds = 0; rounds < 3000 && shown(x, y) != wanted; ++rounds)
		pump();
	return shown(x, y) == wanted;
}

/* A menu says it is about to open before the holder shows it: a press before that would reach the window under it. */
static void wait_menu(void)
{
	for (int rounds = 0; rounds < 100; ++rounds)
		pump();
}

/* Asks the guest until it answers with what is wanted. */
static int wait_answer(HWND window, UINT question, LRESULT wanted)
{
	int rounds;
	for (rounds = 0; rounds < 1000; ++rounds) {
		if (SendMessageW(window, question, 0, 0) == wanted)
			return 1;
		pump();
	}
	return 0;
}

static void click(int x, int y)
{
	INPUT input[2] = {0};
	POINT at = {x, y};
	ClientToScreen(outer, &at);
	SetCursorPos(at.x, at.y);
	input[0].type = input[1].type = INPUT_MOUSE;
	input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
	input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
	SendInput(2, input, sizeof *input);
}

static void type(WORD key)
{
	INPUT input[2] = {0};
	input[0].type = input[1].type = INPUT_KEYBOARD;
	input[0].ki.wVk = input[1].ki.wVk = key;
	input[1].ki.dwFlags = KEYEVENTF_KEYUP;
	SendInput(2, input, sizeof *input);
}

static int run_outer(HANDLE process)
{
	RECT place;
	POINT corner = {0, 0};
	HWND inside;
	if (!wait_color(50, 30, RGB(0, 200, 0)))
		return 10;
	/* Only its own place is the guest's. */
	if (shown(19, 30) != RGB(200, 0, 0) || shown(80, 30) != RGB(200, 0, 0) || shown(50, 9) != RGB(200, 0, 0) || shown(50, 50) != RGB(200, 0, 0))
		return 11;
	if (!(inside = FindWindowExW(outer, NULL, guest_class, NULL)))
		return 12;
	if (!SendMessageW(inside, WM_APP + 4, 0, 0) || !wait_color(50, 30, RGB(0, 0, 200)))
		return 13;
	/* What the holder paints anew does not cover it. */
	InvalidateRect(outer, NULL, TRUE);
	UpdateWindow(outer);
	if (!wait_color(50, 30, RGB(0, 0, 200)))
		return shown(50, 30) == RGB(200, 0, 0) ? 14 : 15;
	if (shown(10, 80) != RGB(200, 0, 0))
		return shown(10, 80) == CLR_INVALID ? 16 : 17;
	SetFocus(outer);
	click(25, 18);
	if (!wait_answer(inside, WM_APP + 1, 1) || pressed)
		return 20;
	if (SendMessageW(inside, WM_APP + 2, 0, 0) != (5 << 16 | 8))
		return 21;
	/* The guest took the keyboard with the press: the keys are its own now, until the holder focuses a window again. */
	for (int rounds = 0; rounds < 1000 && !lost; ++rounds)
		pump();
	if (!lost)
		return 22;
	type('R');
	if (!wait_answer(inside, WM_APP + 3, 'R') || typed)
		return 23;
	/* A menu the guest opens takes the keys, and a press outside it closes it and is spent with that. */
	if (!SendMessageW(inside, WM_APP + 5, 0, 0) || !wait_answer(inside, WM_APP + 7, 1))
		return 25;
	type(VK_DOWN);
	type(VK_DOWN);
	type(VK_RETURN);
	if (!wait_answer(inside, WM_APP + 8, 12))
		return 26;
	if (!SendMessageW(inside, WM_APP + 5, 0, 0) || !wait_answer(inside, WM_APP + 7, 1))
		return 27;
	wait_menu();
	click(150, 80);
	if (!wait_answer(inside, WM_APP + 8, 0) || pressed)
		return 28;
	click(150, 80);
	for (int rounds = 0; rounds < 1000 && !pressed; ++rounds)
		pump();
	if (pressed != 1 || GetFocus() != outer || SendMessageW(inside, WM_APP + 1, 0, 0) != 1)
		return 24;
	/* The holder moves the guest, and its own window with it. */
	if (!MoveWindow(inside, 100, 40, 50, 30, TRUE) || !wait_color(120, 60, RGB(0, 0, 200)) || !wait_color(50, 30, RGB(200, 0, 0)))
		return 30;
	SetWindowPos(outer, NULL, 90, 80, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
	ClientToScreen(outer, &corner);
	GetWindowRect(inside, &place);
	if (place.left != corner.x + 100 || place.top != corner.y + 40 || place.right != place.left + 50)
		return 31;
	ShowWindow(inside, SW_HIDE);
	if (!wait_color(120, 60, RGB(200, 0, 0)))
		return 32;
	/* The guest goes with the window it lies in. */
	DestroyWindow(outer);
	for (int rounds = 0; rounds < 1500 && WaitForSingleObject(process, 0) != WAIT_OBJECT_0; ++rounds)
		pump();
	return WaitForSingleObject(process, 0) == WAIT_OBJECT_0 ? 0 : 33;
}

int raven_entry(void)
{
	const wchar_t *line = GetCommandLineW();
	wchar_t path[MAX_PATH], command[MAX_PATH + 64];
	RECT frame = {0, 0, 200, 100};
	STARTUPINFOW startup = {sizeof(startup)};
	PROCESS_INFORMATION information;
	WNDCLASSW definition = {0};
	DWORD code = 0;
	int failed;
	definition.lpfnWndProc = procedure;
	definition.hInstance = GetModuleHandleW(NULL);
	definition.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	definition.lpszClassName = guest_class;
	RegisterClassW(&definition);
	for (; *line; ++line)
		if (line[0] == L'/' && line[1] == L'g' && line[2] == L':') {
			ULONG_PTR parent = 0;
			for (line += 3; *line >= L'0' && *line <= L'9'; ++line)
				parent = parent * 10 + (ULONG_PTR)(*line - L'0');
			return run_guest((HWND)parent);
		}
	definition.lpszClassName = outer_class;
	RegisterClassW(&definition);
	AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
	outer = CreateWindowExW(0, outer_class, L"Outer", WS_OVERLAPPEDWINDOW, 60, 60, frame.right - frame.left, frame.bottom - frame.top, NULL, NULL,
		definition.hInstance, NULL);
	if (!outer)
		return 1;
	ShowWindow(outer, SW_SHOWNORMAL);
	UpdateWindow(outer);
	if (!GetModuleFileNameW(NULL, path, MAX_PATH))
		return 2;
	wsprintfW(command, L"\"%s\" /g:%lu", path, (DWORD)(ULONG_PTR)outer);
	if (!CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &information))
		return 3;
	failed = run_outer(information.hProcess);
	/* The second process's own failure says more than what the first saw of it. */
	if (GetExitCodeProcess(information.hProcess, &code) && code && code != STILL_ACTIVE)
		return (int)code;
	/* What is left of it would hold the runtime's output open. */
	if (failed)
		TerminateProcess(information.hProcess, 1);
	return failed;
}
