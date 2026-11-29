// A program that polls GetAsyncKeyState, as a game's input loop does, and reads no message while it polls: the harness presses Enter once
// the title says the window is ready and lets it go a moment later, and the program sees it go down and come back up.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	return DefWindowProcW(window, message, wparam, lparam);
}

// Polls until Enter is down (or up, for `down` 0); 0 when it did not come within four seconds.
static int wait_for_enter(int down, unsigned *polls)
{
	const DWORD start = GetTickCount();
	for (;;) {
		for (int round = 0; round < 1000; ++round) {
			++*polls;
			if (((GetAsyncKeyState(VK_RETURN) & 0x8000) != 0) == down)
				return 1;
		}
		if (GetTickCount() - start > 4000)
			return 0;
		Sleep(1);
	}
}

int raven_entry(void)
{
	WNDCLASSW definition = {0};
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"RavenAsyncKeys";
	if (!RegisterClassW(&definition))
		return 1;
	HWND window = CreateWindowExW(0, definition.lpszClassName, L"async", WS_POPUP | WS_VISIBLE, 0, 0, 32, 32, NULL, NULL, definition.hInstance,
		NULL);
	if (!window)
		return 2;
	if (GetAsyncKeyState(VK_RETURN) & 0x8000)
		return 3;
	if (!SetWindowTextW(window, L"async: ready"))
		return 4;
	// The messages are read once, as a game does at the start of a frame, which shows the new title; the key comes after.
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
	unsigned polls = 0;
	if (!wait_for_enter(1, &polls))
		return 5;
	if (!wait_for_enter(0, &polls))
		return 6;
	if (!DestroyWindow(window) || !UnregisterClassW(definition.lpszClassName, definition.hInstance))
		return 7;
	return 0;
}
