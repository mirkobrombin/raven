/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The functions of user32 few programs call: windows arranged in their parent, menus by their items, words and help numbers of windows,
 * the reasons a window gives against a shutdown, icons and their names, and the forms with no letter at the end. */
#include <windows.h>
#include <shellscalingapi.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;
static HWND parent;

static RECT place_of(HWND window)
{
	RECT place;
	GetWindowRect(window, &place);
	return place;
}

static int check_arranging(void)
{
	HWND children[3];
	RECT places[3], shared;
	int index;
	for (index = 0; index < 3; ++index) {
		children[index] = CreateWindowExW(0, L"RavenArranged", L"child", WS_CHILD | WS_VISIBLE | WS_CAPTION | WS_THICKFRAME, 0, 0, 50, 50, parent, NULL, NULL, NULL);
		CHECK(children[index]);
	}
	CHECK(TileWindows(parent, MDITILE_VERTICAL, NULL, 3, children) == 3);
	for (index = 0; index < 3; ++index)
		places[index] = place_of(children[index]);
	CHECK(!IntersectRect(&shared, &places[0], &places[1]) && !IntersectRect(&shared, &places[1], &places[2]) && !IntersectRect(&shared, &places[0], &places[2]));
	CHECK(places[0].top == places[1].top && places[1].top == places[2].top);
	CHECK(CascadeWindows(parent, 0, NULL, 3, children) == 3);
	for (index = 0; index < 3; ++index)
		places[index] = place_of(children[index]);
	CHECK(places[0].left != places[1].left && places[0].top != places[1].top && places[1].left != places[2].left);
	BOOL (WINAPI *const top_level)(HWND) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "IsTopLevelWindow");
	CHECK(top_level && top_level(parent) && !top_level(children[0]));
	for (index = 0; index < 3; ++index)
		DestroyWindow(children[index]);
	return 0;
}

static int check_menus(void)
{
	const HMENU menu = CreatePopupMenu();
	MENUITEMINFOA item = {sizeof item};
	WCHAR wide[16];
	char text[16];
	item.fMask = MIIM_STRING | MIIM_ID;
	item.dwTypeData = "First";
	item.wID = 7;
	CHECK(InsertMenuItemA(menu, 0, TRUE, &item));
	CHECK(GetMenuStringW(menu, 7, wide, 16, MF_BYCOMMAND) == 5 && !lstrcmpW(wide, L"First"));
	item.dwTypeData = "Other";
	CHECK(SetMenuItemInfoA(menu, 7, FALSE, &item));
	item.dwTypeData = text;
	item.cch = sizeof text;
	CHECK(GetMenuItemInfoA(menu, 7, FALSE, &item) && item.cch == 5 && !lstrcmpA(text, "Other") && item.wID == 7);
	CHECK(ChangeMenuW(menu, 0, L"Last", 8, MF_APPEND) && GetMenuItemCount(menu) == 2 && GetMenuItemID(menu, 1) == 8);
	CHECK(ChangeMenuW(menu, 7, NULL, 0, MF_DELETE | MF_BYCOMMAND) && GetMenuItemCount(menu) == 1);
	CHECK(SetMenuContextHelpId(menu, 12) && GetMenuContextHelpId(menu) == 12);
	CHECK(DestroyMenu(menu));
	return 0;
}

static int check_windows(void)
{
	BOOL (WINAPI *const create)(HWND, const WCHAR *) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ShutdownBlockReasonCreate");
	BOOL (WINAPI *const ask)(HWND, WCHAR *, DWORD *) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ShutdownBlockReasonQuery");
	BOOL (WINAPI *const destroy)(HWND) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ShutdownBlockReasonDestroy");
	WCHAR reason[32], module[MAX_PATH], own[MAX_PATH];
	DWORD size = 32;
	CHECK(create && ask && destroy);
	CHECK(create(parent, L"Saving") && ask(parent, reason, &size) && !lstrcmpW(reason, L"Saving"));
	CHECK(destroy(parent) && (size = 32, !ask(parent, reason, &size)));
	CHECK(SetWindowContextHelpId(parent, 34) && GetWindowContextHelpId(parent) == 34);
	CHECK(!SetWindowWord(parent, 0, 0x1234) && GetWindowWord(parent, 0) == 0x1234 && SetWindowWord(parent, 0, 1) == 0x1234);
	CHECK(GetWindowModuleFileNameW(parent, module, MAX_PATH) && GetModuleFileNameW(NULL, own, MAX_PATH) && !lstrcmpiW(module, own));
	CHECK(SetProcessDefaultLayout(0));
	return 0;
}

static int check_input(void)
{
	const UINT before = GetDoubleClickTime();
	POINT cursor, physical;
	CHECK(before);
	CHECK(SetDoubleClickTime(321) && GetDoubleClickTime() == 321);
	CHECK(SetDoubleClickTime(before) && GetDoubleClickTime() == before);
	CHECK(OemKeyScan('A') == 0x1001e && OemKeyScan('a') == 0x1e);
	CHECK(GetCursorPos(&cursor) && GetPhysicalCursorPos(&physical) && cursor.x == physical.x && cursor.y == physical.y);
	return 0;
}

static int check_icons(void)
{
	ICONINFOEXW about = {sizeof about};
	const HICON shared = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
	HICON made = NULL;
	UINT identifier = 0;
	char system[MAX_PATH];
	CHECK(shared && GetIconInfoExW(shared, &about) && about.fIcon && about.hbmMask);
	DeleteObject(about.hbmMask);
	if (about.hbmColor)
		DeleteObject(about.hbmColor);
	GetSystemDirectoryA(system, MAX_PATH);
	lstrcatA(system, "\\shell32.dll");
	/* Asked for no icons, the function counts those of the file. */
	const UINT count = PrivateExtractIconsA(system, 0, 32, 32, NULL, NULL, 0, 0);
	if (count && count != 0xffffffff) {
		CHECK(PrivateExtractIconsA(system, 0, 32, 32, &made, &identifier, 1, 0) == 1 && made);
		CHECK(DestroyIcon(made));
	}
	return 0;
}

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) { return DefWindowProcW(window, message, wparam, lparam); }

void raven_entry(void)
{
	static int (*const parts[])(void) = {check_arranging, check_menus, check_windows, check_input, check_icons};
	static const char *const names[] = {"arranging", "menus", "windows", "input", "icons"};
	const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
	WNDCLASSW kind = {0};
	char line[128];
	DWORD done;
	int failures = 0;
	kind.lpfnWndProc = procedure;
	kind.hInstance = GetModuleHandleW(NULL);
	kind.lpszClassName = L"RavenArranged";
	kind.cbWndExtra = 8;
	RegisterClassW(&kind);
	parent = CreateWindowExW(0, L"RavenArranged", L"parent", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 640, 480, NULL, NULL, kind.hInstance, NULL);
	for (int index = 0; index < (int)ARRAYSIZE(parts); ++index) {
		const int failed = parts[index]();
		if (failed)
			WriteFile(output, line, wsprintfA(line, "FAIL %s, line %d, error %lu\r\n", names[index], failed, GetLastError()), &done, NULL);
		failures += failed != 0;
	}
	if (!failures)
		WriteFile(output, line, wsprintfA(line, "%d checks passed\r\n", checks), &done, NULL);
	ExitProcess(failures);
}
