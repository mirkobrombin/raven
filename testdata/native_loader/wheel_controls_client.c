/* The mouse wheel sent straight to controls: which of them use it, which pass it to the window around them, and what they answer. The
   exit code names the first check that failed. */
#include <windows.h>
#include <commctrl.h>

#include "sixth_controls.h"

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

/* The sixth version of the controls, which a program asks for in its manifest. */
static HANDLE sixth_version(void)
{
	static const char text[] = "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\"><dependency><dependentAssembly>"
		"<assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\" processorArchitecture=\"*\" "
		"publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/></dependentAssembly></dependency></assembly>";
	WCHAR directory[MAX_PATH], path[MAX_PATH];
	DWORD written;
	if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"whl", 0, path))
		return INVALID_HANDLE_VALUE;
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, text, sizeof(text) - 1, &written, NULL);
	CloseHandle(file);
	ACTCTXW context = {sizeof(context)};
	context.lpSource = path;
	HANDLE made = CreateActCtxW(&context);
	DeleteFileW(path);
	return made;
}

int raven_entry(void)
{
	INITCOMMONCONTROLSEX classes = {sizeof classes, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES};
	WNDCLASSW type = {0};
	UINT lines = 3;
	InitCommonControlsEx(&classes);
	SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
	type.lpfnWndProc = panel_procedure;
	type.lpszClassName = L"WheelPanel";
	if (!RegisterClassW(&type))
		return 1;
	type.lpfnWndProc = DefWindowProcW;
	type.lpszClassName = L"WheelPlain";
	if (!RegisterClassW(&type))
		return 2;
	HWND panel = CreateWindowExW(0, L"WheelPanel", L"wheel", WS_POPUP, 0, 0, 300, 200, NULL, NULL, NULL, NULL);

	/* A window without a use for it hands the wheel up, and does not tell what became of it. */
	HWND outer = child(panel, L"WheelPlain", 0), inner = child(outer, L"WheelPlain", 0);
	if (!inner || turn(inner, -120, 0) || wheels != 1)
		return 3;
	if (turn(child(panel, L"Static", 0), 120, 0) || wheels != 1)
		return 4;

	/* An edit of one line passes it on; one of many lines keeps it and scrolls when it has a scroll bar. */
	if (turn(child(panel, L"Edit", 0), -120, 0) || wheels != 1)
		return 5;
	for (int bar = 0; bar < 2; bar++) {
		HWND edit = child(panel, L"Edit", ES_MULTILINE | (bar ? WS_VSCROLL : 0));
		SetWindowTextW(edit, L"1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7\r\n8\r\n9\r\n10\r\n11\r\n12\r\n13\r\n14\r\n15\r\n16\r\n17\r\n18\r\n19\r\n20");
		if (turn(edit, -120, 0) != 1 || wheels || SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0) != (bar ? (int)lines : 0))
			return 6 + bar;
	}

	/* A list keeps it whether or not it can scroll, a notch in two halves included; with Ctrl it is the panel's. */
	HWND list = child(panel, WC_LISTVIEWW, LVS_REPORT | LVS_NOCOLUMNHEADER);
	LVCOLUMNW column = {LVCF_WIDTH};
	column.cx = 60;
	SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
	if (turn(list, -120, 0) != 1 || wheels)
		return 8;
	LVITEMW item = {0};
	for (item.iItem = 0; item.iItem < 40; item.iItem++)
		SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
	if (turn(list, -60, 0) != 1 || SendMessageW(list, LVM_GETTOPINDEX, 0, 0))
		return 9;
	if (turn(list, -60, 0) != 1 || SendMessageW(list, LVM_GETTOPINDEX, 0, 0) != (int)lines || wheels)
		return 10;
	if (turn(list, -120, MK_CONTROL) || wheels != 1 || SendMessageW(list, LVM_GETTOPINDEX, 0, 0) != (int)lines)
		return 11;

	/* Icons that all fit stay where they are. */
	POINT icon, turned;
	HWND icons = child(panel, WC_LISTVIEWW, LVS_ICON);
	item.iItem = 0;
	SendMessageW(icons, LVM_INSERTITEMW, 0, (LPARAM)&item);
	SetWindowPos(icons, NULL, 0, 0, 280, 190, SWP_NOZORDER);
	SendMessageW(icons, LVM_GETITEMPOSITION, 0, (LPARAM)&icon);
	if (turn(icons, -120, 0) != 1 || !SendMessageW(icons, LVM_GETITEMPOSITION, 0, (LPARAM)&turned) || turned.x != icon.x || turned.y != icon.y)
		return 13;

	int failed = check_trackbars(panel, 1);
	if (failed)
		return 20 + failed;
	ULONG_PTR cookie;
	if (!ActivateActCtx(sixth_version(), &cookie))
		return 12;
	failed = check_trackbars(panel, 2);
	if (failed)
		return 30 + failed;
	DestroyWindow(panel);
	return 0;
}
