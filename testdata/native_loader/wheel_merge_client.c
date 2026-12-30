/* A program that does not read its queue while the wheel turns: the notches of each direction wait as one message, which holds them all,
 * unless something else of the mouse came between them. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static HWND window;

static void turn_wheel(DWORD flags, int steps, int times)
{
	INPUT input = {INPUT_MOUSE};
	input.mi.dwFlags = flags;
	input.mi.mouseData = (DWORD)steps;
	while (times--)
		SendInput(1, &input, sizeof(input));
}

/* The turns of all the wheel messages of a kind, and how many messages there were. */
static int read_wheel(UINT kind, int *count)
{
	MSG message;
	int turned = 0;
	*count = 0;
	while (PeekMessageW(&message, window, kind, kind, PM_REMOVE)) {
		turned += GET_WHEEL_DELTA_WPARAM(message.wParam);
		++*count;
	}
	return turned;
}

int raven_entry(void)
{
	static const WNDCLASSW blank;
	WNDCLASSW definition = blank;
	INPUT button = {INPUT_MOUSE};
	MSG message;
	int count;

	definition.lpfnWndProc = DefWindowProcW;
	definition.lpszClassName = L"raven.wheel.merge";
	if (!RegisterClassW(&definition))
		return 1;
	window = CreateWindowExW(0, definition.lpszClassName, L"wheel", WS_POPUP | WS_VISIBLE, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
	if (!window || !SetCursorPos(20, 20))
		return 2;
	SetFocus(window);
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);

	turn_wheel(MOUSEEVENTF_WHEEL, -WHEEL_DELTA, 10);
	if (read_wheel(WM_MOUSEWHEEL, &count) != -10 * WHEEL_DELTA || count != 1)
		return 10;
	turn_wheel(MOUSEEVENTF_HWHEEL, 15, 10);
	if (read_wheel(WM_MOUSEHWHEEL, &count) != 150 || count != 1)
		return 11;
	/* A message the program posts itself is no input. */
	turn_wheel(MOUSEEVENTF_WHEEL, WHEEL_DELTA, 1);
	PostMessageW(window, WM_APP, 0, 0);
	turn_wheel(MOUSEEVENTF_WHEEL, WHEEL_DELTA, 1);
	if (read_wheel(WM_MOUSEWHEEL, &count) != 2 * WHEEL_DELTA || count != 1)
		return 12;
	turn_wheel(MOUSEEVENTF_WHEEL, WHEEL_DELTA, 2);
	turn_wheel(MOUSEEVENTF_HWHEEL, WHEEL_DELTA, 1);
	turn_wheel(MOUSEEVENTF_WHEEL, WHEEL_DELTA, 1);
	if (read_wheel(WM_MOUSEWHEEL, &count) != 3 * WHEEL_DELTA || count != 2)
		return 13;
	button.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
	turn_wheel(MOUSEEVENTF_WHEEL, WHEEL_DELTA, 1);
	SendInput(1, &button, sizeof(button));
	turn_wheel(MOUSEEVENTF_WHEEL, WHEEL_DELTA, 1);
	if (read_wheel(WM_MOUSEWHEEL, &count) != 2 * WHEEL_DELTA || count != 2)
		return 14;
	DestroyWindow(window);
	return 0;
}
