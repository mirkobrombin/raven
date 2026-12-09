// A layered window updated from a thread that does not own it, while its owner thread sits in a plain wait (WaitForSingleObject, no
// message loop). UpdateLayeredWindow moves the window, and the move must not wait for the owner thread to answer a message: the
// owner is not pumping, so it never would, and both threads hang. This is the shape a WPF program shows at startup when another
// thread fades its splash window while the main thread waits for it. The exit code names the first check that failed:
// 3 means the update did not return within the time allowed (the hang), 4 that it returned an error, 5 that the window did not move,
// 6 that it did not get the size asked for.
// Without arguments the update leaves the window where it is and changes only its picture (a fade, as a splash screen does); with
// "move" it also puts the window somewhere else, and with "resize" it changes its size too.
#include <windows.h>

enum { image_size = 100, resized = 40, wait_ms = 8000 };

static HWND layered;
static HANDLE updated;
static volatile LONG update_result = -1;
static int resize, move;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	return DefWindowProcW(window, message, wparam, lparam);
}

static DWORD WINAPI updater(void *unused)
{
	BITMAPINFO info = {0};
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = image_size;
	info.bmiHeader.biHeight = -image_size;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	void *bits = NULL;
	HDC screen = GetDC(NULL);
	HDC memory = CreateCompatibleDC(screen);
	HBITMAP bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	if (bitmap && bits) {
		SelectObject(memory, bitmap);
		for (int at = 0; at < image_size * image_size; ++at)
			((DWORD *)bits)[at] = 0xff00ff00;
	}
	POINT position = move ? (POINT){300, 200} : (POINT){10, 10};
	POINT origin = {0, 0};
	SIZE size = {resize ? resized : image_size, resize ? resized : image_size};
	BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
	// From a thread that is not the one that created the window.
	InterlockedExchange(&update_result, UpdateLayeredWindow(layered, screen, &position, &size, memory, &origin, 0, &blend, ULW_ALPHA) ? 0 : 1);
	SetEvent(updated);
	return 0;
}

int raven_entry(void)
{
	for (const char *at = GetCommandLineA(); *at; ++at) {
		if (at[0] == 'r' && at[1] == 'e' && at[2] == 's' && at[3] == 'i' && at[4] == 'z' && at[5] == 'e' && !at[6])
			resize = move = 1;
		if (at[0] == 'm' && at[1] == 'o' && at[2] == 'v' && at[3] == 'e' && !at[4])
			move = 1;
	}
	WNDCLASSW kind = {0};
	kind.lpfnWndProc = procedure;
	kind.hInstance = GetModuleHandleW(NULL);
	kind.lpszClassName = L"RavenLayeredCrossThread";
	if (!RegisterClassW(&kind))
		return 1;
	layered = CreateWindowExW(WS_EX_LAYERED, kind.lpszClassName, L"layered", WS_POPUP | WS_VISIBLE, 10, 10, 100, 100, NULL, NULL,
		kind.hInstance, NULL);
	updated = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!layered || !updated)
		return 2;
	HANDLE thread = CreateThread(NULL, 0, updater, NULL, 0, NULL);
	if (!thread)
		return 2;
	// A plain wait: this thread owns the window and does not look at its queue, as a thread blocked on another thread's work.
	if (WaitForSingleObject(updated, wait_ms) != WAIT_OBJECT_0)
		return 3;
	WaitForSingleObject(thread, wait_ms);
	if (update_result != 0)
		return 4;
	RECT bounds;
	if (!GetWindowRect(layered, &bounds) || bounds.left != (move ? 300 : 10) || bounds.top != (move ? 200 : 10))
		return 5;
	// The size is the one asked for with "resize" and the window's own otherwise.
	if (bounds.right - bounds.left != (resize ? resized : image_size) || bounds.bottom - bounds.top != (resize ? resized : image_size))
		return 6;
	DestroyWindow(layered);
	return 0;
}
