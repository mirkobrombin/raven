/* The mouse wheel sent straight to controls: which of them use it, which pass it to the window around them, and what they answer. The
   exit code names the first check that failed. */
#include <windows.h>
#include <commctrl.h>

static int wheels, tracks, tracked, answer = 7;

static LRESULT CALLBACK panel_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) {
		wheels++;
		return answer;
	}
	if (message == WM_HSCROLL || message == WM_VSCROLL) {
		tracks++;
		tracked = LOWORD(wparam) == TB_THUMBPOSITION ? HIWORD(wparam) : -1;
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static LRESULT turn(HWND window, int delta, UINT keys)
{
	wheels = tracks = 0;
	return SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(keys, (WORD)delta), 0);
}

static HWND child(HWND parent, const WCHAR *type, DWORD style)
{
	return CreateWindowExW(0, type, NULL, WS_CHILD | WS_VISIBLE | style, 0, 0, 120, 60, parent, NULL, NULL, NULL);
}

/* A trackbar at 50 of 0 to 100, with line and page sizes that the wheel does not go by. */
static HWND trackbar(HWND parent, DWORD style)
{
	HWND made = child(parent, TRACKBAR_CLASSW, style);
	SendMessageW(made, TBM_SETLINESIZE, 0, 7);
	SendMessageW(made, TBM_SETPAGESIZE, 0, 30);
	SendMessageW(made, TBM_SETPOS, TRUE, 50);
	return made;
}

static int position(HWND window)
{
	return (int)SendMessageW(window, TBM_GETPOS, 0, 0);
}

static int check_trackbars(HWND panel, int step)
{
	HWND bar = trackbar(panel, 0), other = trackbar(panel, TBS_VERT);
	if (!bar || !other)
		return 1;
	if (turn(bar, -120, 0) != 1 || position(bar) != 50 + step || tracks != 1 || tracked != 50 + step || wheels)
		return 2;
	if (turn(bar, 360, 0) != 1 || position(bar) != 50 - 2 * step || tracks != 1)
		return 3;
	/* Half a notch on one trackbar and half on another make one. */
	if (turn(bar, -60, 0) != 1 || tracks || turn(other, -60, 0) != 1 || position(other) != 50 + step)
		return 4;
	if (turn(bar, -120, MK_CONTROL) || wheels != 1 || tracks || turn(bar, -120, MK_SHIFT) || wheels != 1)
		return 5;
	SendMessageW(bar, TBM_SETPOS, TRUE, 100);
	if (turn(bar, -120, 0) != 1 || tracks || wheels)
		return 6;
	wheels = 0;
	const LRESULT sideways = SendMessageW(other, WM_MOUSEHWHEEL, MAKEWPARAM(0, 120), 0);
	if (step == 1 ? sideways || wheels != 1 || position(other) != 51 : sideways != 1 || wheels || position(other) != 50 + 2 * step)
		return 7;
	HWND turned = trackbar(panel, TBS_DOWNISLEFT);
	if (turn(turned, -120, 0) != 1 || position(turned) != (step == 1 ? 51 : 50 - step))
		return 8;
	return 0;
}
