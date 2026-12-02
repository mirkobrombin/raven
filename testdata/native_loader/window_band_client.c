// user32's GetWindowBand, which Windows does not document and the Windows App SDK asks for: a window a program creates is in the band
// of the desktop's ordinary windows, and a handle that is not a window is refused. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef BOOL (WINAPI *window_band)(HWND, DWORD *);

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	return DefWindowProcW(window, message, wparam, lparam);
}

int raven_entry(void)
{
	window_band band_of = (window_band)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowBand");
	if (!band_of)
		return 1;
	WNDCLASSW kind = {0};
	kind.lpfnWndProc = procedure;
	kind.hInstance = GetModuleHandleW(NULL);
	kind.lpszClassName = L"RavenWindowBand";
	HWND window = RegisterClassW(&kind) ?
		CreateWindowExW(0, kind.lpszClassName, L"band", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, kind.hInstance, NULL) : NULL;
	if (!window)
		return 2;
	// ZBID_DESKTOP.
	DWORD band = 0;
	if (!band_of(window, &band) || band != 1)
		return 3;
	SetLastError(0);
	if (band_of((HWND)(ULONG_PTR)0x1234, &band) || GetLastError() != ERROR_INVALID_WINDOW_HANDLE)
		return 4;
	DestroyWindow(window);
	return 0;
}
