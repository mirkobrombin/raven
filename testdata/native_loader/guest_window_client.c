// A window of one process inside a window of another, as a page engine's view lies in the window of the program that started it. The
// program starts itself again with its window's handle; the second process makes a child there and paints it, and the first sees the
// child's pixels in its own frame, sends it the pointer and the keyboard, moves it, and takes it along when its window goes. Returns the
// number of the first check that failed, those of the second process above 100.

#include <windows.h>

static const wchar_t outer_class[] = L"RavenOuterWindow", guest_class[] = L"RavenGuestWindow";
static HWND outer, guest;
static int pressed, typed, pressed_x, pressed_y, lost;
static COLORREF color = RGB(0, 200, 0);

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	PAINTSTRUCT paint;
	HBRUSH brush;
	switch (message) {
	case WM_PAINT:
		BeginPaint(window, &paint);
		brush = CreateSolidBrush(window == outer ? RGB(200, 0, 0) : color);
		FillRect(paint.hdc, &paint.rcPaint, brush);
		DeleteObject(brush);
		EndPaint(window, &paint);
		return 0;
	case WM_LBUTTONDOWN:
		++pressed;
		pressed_x = (short)LOWORD(lparam);
		pressed_y = (short)HIWORD(lparam);
		SetFocus(window);
		return 0;
	case WM_KEYDOWN:
		typed = (int)wparam;
		return 0;
	case WM_KILLFOCUS:
		lost = 1;
		break;
	case WM_APP + 1: return pressed;
	case WM_APP + 2: return pressed_x << 16 | pressed_y;
	case WM_APP + 3: return typed;
	case WM_APP + 4:
		color = RGB(0, 0, 200);
		InvalidateRect(window, NULL, FALSE);
		return 1;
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
	Sleep(2);
}

/* The second process: a child at 20, 10 of the first one's window, until it is destroyed with it. */
static int run_guest(HWND parent)
{
	RECT place, client;
	POINT corner = {0, 0};
	MSG message;
	if (!IsWindow(parent))
		return 101;
	guest = CreateWindowExW(0, guest_class, L"Guest", WS_CHILD, 20, 10, 60, 40, parent, (HMENU)7, GetModuleHandleW(NULL), NULL);
	if (!guest)
		return 102;
	if (GetParent(guest) != parent || GetAncestor(guest, GA_ROOT) != parent || !IsChild(parent, guest))
		return 103;
	ClientToScreen(parent, &corner);
	GetWindowRect(guest, &place);
	if (place.left != corner.x + 20 || place.top != corner.y + 10 || place.right - place.left != 60 || corner.x < 50)
		return 104;
	GetClientRect(parent, &client);
	if (client.right != 200 || client.bottom != 100)
		return 105;
	ShowWindow(guest, SW_SHOW);
	while (IsWindow(guest) && GetMessageW(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	return IsWindow(guest) ? 106 : 0;
}

static COLORREF shown(int x, int y)
{
	HDC dc = GetDC(outer);
