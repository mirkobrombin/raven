/* What a minimized owner does to the windows it owns, and what a window returns to. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static HWND owner, dialog, second;
static int closing, opening;
static WPARAM size_kind = 99;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_SIZE && window == owner)
		size_kind = wparam;
	if (message == WM_SHOWWINDOW && window == dialog) {
		closing += !wparam && lparam == SW_PARENTCLOSING;
		opening += wparam && lparam == SW_PARENTOPENING;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static HWND make(HWND parent, DWORD style)
{
	return CreateWindowExW(0, L"raven.owned.windows", L"owned", style, 20, 30, 300, 200, parent, NULL, GetModuleHandleW(NULL), NULL);
}

int raven_entry(void)
{
	WNDCLASSW definition = {0};
	WINDOWPLACEMENT place = {sizeof(place)};
	RECT normal, area;
	definition.lpfnWndProc = procedure;
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpszClassName = L"raven.owned.windows";
	if (!RegisterClassW(&definition))
		return 1;
	owner = make(NULL, WS_OVERLAPPEDWINDOW);
	dialog = make(owner, WS_POPUP | WS_CAPTION);
	second = make(owner, WS_POPUP | WS_CAPTION);
	/* A window that was never shown would be shown normally. */
	if (!owner || !dialog || !second || !GetWindowPlacement(owner, &place) || place.showCmd != SW_SHOWNORMAL)
		return 2;
	ShowWindow(owner, SW_SHOW);
	if (GetLastActivePopup(owner) != owner)
		return 3;
	ShowWindow(dialog, SW_SHOW);
	if (GetActiveWindow() != dialog || GetLastActivePopup(owner) != dialog || GetLastActivePopup(dialog) != dialog)
		return 4;

	/* The dialog goes with its owner and comes back with it; the window that was hidden before stays so. */
	EnableWindow(owner, FALSE);
	ShowWindow(owner, SW_MINIMIZE);
	if (IsWindowVisible(dialog) || closing != 1 || size_kind != SIZE_MINIMIZED || !IsIconic(owner))
		return 5;
	ShowWindow(owner, SW_RESTORE);
	if (!IsWindowVisible(dialog) || opening != 1 || IsWindowVisible(second) || size_kind != SIZE_RESTORED)
		return 6;
	/* The dialog that disabled its owner gets the keyboard, not the owner. */
	if (GetActiveWindow() != dialog)
		return 7;
	EnableWindow(owner, TRUE);
	if (!ShowOwnedPopups(owner, FALSE) || IsWindowVisible(dialog) || !ShowOwnedPopups(owner, TRUE) || !IsWindowVisible(dialog))
		return 8;
	/* Hidden by the program meanwhile, it does not come back. */
	ShowOwnedPopups(owner, FALSE);
	ShowWindow(dialog, SW_HIDE);
	ShowOwnedPopups(owner, TRUE);
	if (IsWindowVisible(dialog))
		return 9;

	/* Maximized, minimized and restored is maximized again, and then normal. */
	GetWindowRect(owner, &normal);
	ShowWindow(owner, SW_MAXIMIZE);
	ShowWindow(owner, SW_MINIMIZE);
	if (!GetWindowPlacement(owner, &place) || place.showCmd != SW_SHOWMINIMIZED || place.flags != WPF_RESTORETOMAXIMIZED)
		return 10;
	if (!EqualRect(&place.rcNormalPosition, &normal))
		return 11;
	ShowWindow(owner, SW_RESTORE);
	if (!IsZoomed(owner) || size_kind != SIZE_MAXIMIZED)
		return 12;
	ShowWindow(owner, SW_RESTORE);
	if (IsZoomed(owner) || !GetWindowRect(owner, &area) || !EqualRect(&area, &normal))
		return 13;

	/* A maximized placement fills the screen, and its rectangle waits for the restoring. */
	place.length = sizeof(place);
	place.flags = 0;
	place.showCmd = SW_SHOWMAXIMIZED;
	SetRect(&place.rcNormalPosition, 40, 50, 440, 350);
	if (!SetWindowPlacement(owner, &place) || !IsZoomed(owner) || !GetWindowRect(owner, &area) || EqualRect(&area, &place.rcNormalPosition))
		return 14;
	ShowWindow(owner, SW_RESTORE);
	if (!GetWindowRect(owner, &area) || !EqualRect(&area, &place.rcNormalPosition))
		return 15;
	DestroyWindow(owner);
	return 0;
}
