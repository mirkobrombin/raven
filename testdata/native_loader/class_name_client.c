// A class whose name holds characters outside ASCII registers, matches regardless of case and reads back unchanged.
#include <windows.h>

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	return DefWindowProcW(window, message, wparam, lparam);
}

static int same(const WCHAR *a, const WCHAR *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return *a == *b;
}

int raven_entry(void)
{
	static const WCHAR name[] = L"R\x00e9sum\x00e9 Window\x2122";
	static const WCHAR upper[] = L"R\x00c9SUM\x00c9 WINDOW\x2122";
	static const WCHAR lower[] = L"r\x00e9sum\x00e9 window\x2122";
	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSEXW definition = {sizeof(definition)};
	definition.lpfnWndProc = procedure;
	definition.hInstance = instance;
	definition.cbWndExtra = 0x80;
	definition.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	definition.lpszClassName = name;
	if (!RegisterClassExW(&definition))
		return 1;
	definition.lpszClassName = upper;
	if (RegisterClassExW(&definition) || GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		return 2;
	HWND window = CreateWindowExW(0, upper, L"title", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, NULL, instance, NULL);
	if (!window)
		return 3;
	WCHAR wide[64];
	if (GetClassNameW(window, wide, 64) != lstrlenW(name) || !same(wide, name))
		return 4;
	char narrow[64];
	if (GetClassNameA(window, narrow, 64) != lstrlenW(name) || (unsigned char)narrow[1] != 0xe9 || (unsigned char)narrow[lstrlenW(name) - 1] != 0x99 ||
		narrow[lstrlenW(name)])
		return 5;
	if (FindWindowW(lower, NULL) != window)
		return 6;
	WNDCLASSEXW found = {sizeof(found)};
	if (!GetClassInfoExW(instance, lower, &found) || found.cbWndExtra != 0x80)
		return 7;
	DestroyWindow(window);
	if (!UnregisterClassW(lower, instance))
		return 8;
	return 0;
}
