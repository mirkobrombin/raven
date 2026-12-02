// SendInput as Microsoft documents it: the keys and buttons it types reach the window with the focus, or the one under the cursor, as the
// keyboard and mouse would send them, the key state changes at once, and a size of INPUT that is not the caller's fails with
// ERROR_INVALID_PARAMETER. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static struct {
	UINT message;
	WPARAM wparam;
	LPARAM lparam;
} seen[64];
static int count;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if ((message >= WM_KEYFIRST && message <= WM_KEYLAST) || (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST && message != WM_MOUSEMOVE))
		if (count < 64) {
			seen[count].message = message;
			seen[count].wparam = wparam;
			seen[count].lparam = lparam;
			++count;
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
}

static INPUT key(WORD vk, WORD scan, DWORD flags)
{
	INPUT input = {0};
	input.type = INPUT_KEYBOARD;
	input.ki.wVk = vk;
	input.ki.wScan = scan;
	input.ki.dwFlags = flags;
	return input;
}

static INPUT mouse(LONG dx, LONG dy, DWORD data, DWORD flags)
{
	INPUT input = {0};
	input.type = INPUT_MOUSE;
	input.mi.dx = dx;
	input.mi.dy = dy;
	input.mi.mouseData = data;
	input.mi.dwFlags = flags;
	return input;
}

// Whether the messages seen since the last check are exactly these, message and wParam in turn.
static int got(const UINT *messages, const WPARAM *wparams, int n)
{
	int same = count == n;
	for (int index = 0; same && index < n; ++index)
		same = seen[index].message == messages[index] && seen[index].wparam == wparams[index];
	count = 0;
	return same;
}

int raven_entry(void)
{
	WNDCLASSW definition = {0};
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"RavenSendInput";
	if (!RegisterClassW(&definition))
		return 1;
	HWND window = CreateWindowExW(0, definition.lpszClassName, L"input", WS_POPUP | WS_VISIBLE, 100, 100, 200, 200, NULL, NULL,
		definition.hInstance, NULL);
	if (!window)
		return 2;
	SetForegroundWindow(window);
	SetFocus(window);
	pump();
	count = 0;
	INPUT inputs[4] = {key('A', 0, 0)};
	SetLastError(0);
	if (SendInput(1, inputs, sizeof(INPUT) - 1) != 0 || GetLastError() != ERROR_INVALID_PARAMETER)
		return 3;
	// A key goes down at once for GetAsyncKeyState, and reaches the focus as WM_KEYDOWN, WM_CHAR and WM_KEYUP with its scan code.
	if (SendInput(1, inputs, sizeof(INPUT)) != 1 || !(GetAsyncKeyState('A') & 0x8000))
		return 4;
	inputs[0] = key('A', 0, KEYEVENTF_KEYUP);
	if (SendInput(1, inputs, sizeof(INPUT)) != 1 || (GetAsyncKeyState('A') & 0x8000))
		return 5;
	pump();
	const UINT typed[] = {WM_KEYDOWN, WM_CHAR, WM_KEYUP};
	const WPARAM letter[] = {'A', 'a', 'A'};
	const LPARAM scan = seen[0].lparam;
	if (!got(typed, letter, 3) || ((scan >> 16) & 0xff) != 0x1e || (scan & 0xffff) != 1)
		return 6;
	// With SHIFT held the letter is a capital, and a key named by its scan code is the key of that scan code.
	inputs[0] = key(VK_SHIFT, 0, 0);
	inputs[1] = key(0, 0x30, KEYEVENTF_SCANCODE);
	inputs[2] = key(0, 0x30, KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP);
	inputs[3] = key(VK_SHIFT, 0, KEYEVENTF_KEYUP);
	if (SendInput(4, inputs, sizeof(INPUT)) != 4)
		return 7;
	pump();
	const UINT shifted[] = {WM_KEYDOWN, WM_KEYDOWN, WM_CHAR, WM_KEYUP, WM_KEYUP};
	const WPARAM capital[] = {VK_SHIFT, 'B', 'B', 'B', VK_SHIFT};
	if (!got(shifted, capital, 5))
		return 8;
	// A character typed as Unicode comes as VK_PACKET, which TranslateMessage turns into the character itself.
	inputs[0] = key(0, 0xe9, KEYEVENTF_UNICODE);
	inputs[1] = key(0, 0xe9, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP);
	if (SendInput(2, inputs, sizeof(INPUT)) != 2)
		return 9;
	pump();
	const UINT unicode[] = {WM_KEYDOWN, WM_CHAR, WM_KEYUP};
	const WPARAM accent[] = {VK_PACKET, 0xe9, VK_PACKET};
	if (!got(unicode, accent, 3))
		return 10;
	// An absolute move puts the cursor on the point of the screen it names, in 65536ths of the screen; a press and a release there reach
	// the window under it, and the wheel turns by the amount given.
	const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
	inputs[0] = mouse(MulDiv(150, 65536, width) + 1, MulDiv(160, 65536, height) + 1, 0, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE);
	inputs[1] = mouse(0, 0, 0, MOUSEEVENTF_LEFTDOWN);
	inputs[2] = mouse(0, 0, 0, MOUSEEVENTF_LEFTUP);
	inputs[3] = mouse(0, 0, WHEEL_DELTA, MOUSEEVENTF_WHEEL);
	if (SendInput(4, inputs, sizeof(INPUT)) != 4)
		return 11;
	POINT cursor;
	if (!GetCursorPos(&cursor) || cursor.x != 150 || cursor.y != 160)
		return 12;
	pump();
	const UINT clicked[] = {WM_LBUTTONDOWN, WM_LBUTTONUP, WM_MOUSEWHEEL};
	const WPARAM buttons[] = {MK_LBUTTON, 0, (WPARAM)WHEEL_DELTA << 16};
	const LPARAM where = seen[0].lparam;
	if (!got(clicked, buttons, 3) || LOWORD(where) != 50 || HIWORD(where) != 60)
		return 13;
	if (!DestroyWindow(window))
		return 14;
	// The mouse as a pointer is chosen once for the process: it stays off until enabled, and the choice cannot be taken back.
	if (IsMouseInPointerEnabled() || !EnableMouseInPointer(TRUE) || !IsMouseInPointerEnabled())
		return 15;
	SetLastError(0);
	if (EnableMouseInPointer(FALSE) || GetLastError() != ERROR_ACCESS_DENIED || !IsMouseInPointerEnabled())
		return 16;
	return 0;
}
