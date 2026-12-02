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
