// GetAncestor as Windows answers it: the parent of a top-level window, owned or not, is the desktop window, the parent of a child is
// its parent, and the root of either is the top-level window. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	return DefWindowProcW(window, message, wparam, lparam);
}

int raven_entry(void)
{
	WNDCLASSW kind = {0};
	kind.lpfnWndProc = procedure;
	kind.hInstance = GetModuleHandleW(NULL);
	kind.lpszClassName = L"RavenAncestor";
	if (!RegisterClassW(&kind))
		return 1;
	HWND desktop = GetDesktopWindow();
	HWND top = CreateWindowExW(0, kind.lpszClassName, L"top", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, kind.hInstance, NULL);
	HWND child = CreateWindowExW(0, kind.lpszClassName, L"child", WS_CHILD, 0, 0, 10, 10, top, NULL, kind.hInstance, NULL);
	HWND owned = CreateWindowExW(0, kind.lpszClassName, L"owned", WS_POPUP, 0, 0, 10, 10, top, NULL, kind.hInstance, NULL);
	if (!desktop || !top || !child || !owned)
		return 2;
	if (GetAncestor(top, GA_PARENT) != desktop || GetAncestor(owned, GA_PARENT) != desktop)
		return 3;
	if (GetAncestor(child, GA_PARENT) != top || GetAncestor(child, GA_ROOT) != top || GetAncestor(top, GA_ROOT) != top)
		return 4;
	if (GetAncestor(owned, GA_ROOTOWNER) != top || GetAncestor(owned, GA_ROOT) != owned)
		return 5;
	DestroyWindow(owned);
	DestroyWindow(top);
	return 0;
}
