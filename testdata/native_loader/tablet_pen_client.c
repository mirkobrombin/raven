#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* A pen over two windows of a program: one that reads WM_POINTER and one that leaves it to the default procedure and gets the mouse. */

static int failed;
static int heard;
static UINT32 pen_id;
static POINTER_PEN_INFO pen, past[8];
static POINTER_DEVICE_INFO device;
static POINTER_DEVICE_PROPERTY properties[8];

static void check(int value, int code)
{
	if (!value && !failed)
		failed = code;
}

static void read_pen(WPARAM wparam)
{
	pen_id = GET_POINTERID_WPARAM(wparam);
	check(GetPointerPenInfo(pen_id, &pen) != 0, 10);
}

/* Each message in the order the steps of the test make them. */
static LRESULT CALLBACK reader(HWND handle, UINT message, WPARAM wparam, LPARAM lparam)
{
	POINTER_INFO plain;
	POINTER_INPUT_TYPE type = 0;
	UINT32 count = 8;

	switch (message) {
	case WM_POINTERENTER:
		check(heard++ == 0, 11);
		read_pen(wparam);
		check(IS_POINTER_NEW_WPARAM(wparam) && IS_POINTER_INRANGE_WPARAM(wparam) && !IS_POINTER_INCONTACT_WPARAM(wparam), 12);
		return 0;
	case WM_POINTERUPDATE:
		read_pen(wparam);
		if (heard == 1) {
			check(GetPointerType(pen_id, &type) && type == PT_PEN, 13);
			check(pen.pointerInfo.pointerType == PT_PEN && pen.pointerInfo.pointerId == pen_id && pen.pointerInfo.hwndTarget == handle, 14);
			check(pen.pointerInfo.ptPixelLocation.x == 20 && pen.pointerInfo.ptPixelLocation.y == 10, 15);
			check(pen.penMask == (PEN_MASK_PRESSURE | PEN_MASK_TILT_X | PEN_MASK_TILT_Y) && !pen.pressure && pen.tiltX == 10 && pen.tiltY == -20, 16);
			check((short)LOWORD(lparam) == 20 && (short)HIWORD(lparam) == 10, 17);
			heard = 2;
		} else if (heard == 3) {
			/* Three steps came before this message was read: they are its history, the newest first. */
			check(pen.pointerInfo.historyCount == 3 && pen.pressure == 1024 && pen.pointerInfo.ptPixelLocation.x == 26, 18);
			check(GetPointerPenInfoHistory(pen_id, &count, past) && count == 3, 19);
			check(past[0].pointerInfo.ptPixelLocation.x == 26 && past[1].pointerInfo.ptPixelLocation.x == 24 &&
				past[2].pointerInfo.ptPixelLocation.x == 22, 20);
			/* The fraction of a pixel shows in the finer position: 22.5 pixels at 96 to the inch. */
			check(past[2].pointerInfo.ptHimetricLocationRaw.x == 595, 21);
			heard = 4;
		}
		return 0;
	case WM_POINTERDOWN:
		check(heard++ == 2, 22);
		read_pen(wparam);
		check(IS_POINTER_INCONTACT_WPARAM(wparam) && IS_POINTER_FIRSTBUTTON_WPARAM(wparam) && pen.pressure == 512, 23);
		check(pen.pointerInfo.ButtonChangeType == POINTER_CHANGE_FIRSTBUTTON_DOWN && (pen.pointerInfo.pointerFlags & POINTER_FLAG_DOWN), 24);
		check(GetPointerInfo(pen_id, &plain) && plain.pointerId == pen_id, 25);
		return 0;
	case WM_POINTERUP:
		/* The tip went up outside the window, which hears of it all the same. */
		check(heard++ == 4, 26);
		read_pen(wparam);
		check(!IS_POINTER_INCONTACT_WPARAM(wparam) && pen.pointerInfo.ButtonChangeType == POINTER_CHANGE_FIRSTBUTTON_UP, 27);
		check((short)LOWORD(lparam) == 90, 28);
		return 0;
	case WM_POINTERLEAVE:
		if (heard == 5)
			heard = 6;
		return 0;
	case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
		check(0, 29);
		return 0;
	case WM_CLOSE:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(handle, message, wparam, lparam);
}

static int from_pen(void)
{
	return (GetMessageExtraInfo() & 0xffffff80) == 0xff515700;
}

/* A program that knows of the mouse alone: a loop of its own follows the drag. */
static LRESULT CALLBACK simple(HWND handle, UINT message, WPARAM wparam, LPARAM lparam)
{
	static int moves;
	MSG next;

	switch (message) {
	case WM_MOUSEMOVE:
		if (heard == 6) {
			check(from_pen() && LOWORD(lparam) == 10 && HIWORD(lparam) == 12 && !(wparam & MK_LBUTTON), 40);
			heard = 7;
		}
		return 0;
	case WM_LBUTTONDOWN:
		check(heard == 7 && from_pen() && LOWORD(lparam) == 10 && (wparam & MK_LBUTTON), 41);
		SetCapture(handle);
		while (GetMessageW(&next, NULL, WM_MOUSEFIRST, WM_MOUSELAST) > 0) {
			if (next.message == WM_MOUSEMOVE && (next.wParam & MK_LBUTTON))
				++moves;
			if (next.message == WM_LBUTTONUP)
				break;
		}
		ReleaseCapture();
		check(moves >= 1 && LOWORD(next.lParam) == 30, 42);
		heard = 8;
		return 0;
	case WM_RBUTTONDOWN:
		check(heard == 8 && from_pen() && !(GetKeyState(VK_LBUTTON) & 0x8000), 43);
		heard = 9;
		return 0;
	case WM_RBUTTONUP:
		check(heard == 9, 44);
		heard = 10;
		return 0;
	}
	return DefWindowProcW(handle, message, wparam, lparam);
}

static void check_device(void)
{
	UINT32 count = 0;
	RECT whole, shown;

	check(GetSystemMetrics(SM_DIGITIZER) == (NID_EXTERNAL_PEN | NID_READY), 60);
	check(GetPointerDevices(&count, NULL) && count == 1, 61);
	check(GetPointerDevices(&count, &device) && count == 1 && device.pointerDeviceType == POINTER_DEVICE_TYPE_EXTERNAL_PEN, 62);
	check(device.productString[0] == 'S' && device.productString[5] == ' ' && device.maxActiveContacts == 1, 63);
	check(device.device == pen.pointerInfo.sourceDevice, 64);
	check(GetPointerDeviceRects(device.device, &whole, &shown) && shown.right > shown.left && whole.right > shown.right, 65);
	count = 8;
	check(GetPointerDeviceProperties(device.device, &count, properties) && count == 6 && properties[2].usageId == 0x30 &&
		properties[2].usagePageId == 0x0d && properties[2].logicalMax == 1024, 66);
	check(!GetPointerDevice((HANDLE)(ULONG_PTR)0x123, &device) && GetLastError() == ERROR_INVALID_PARAMETER, 67);
}

int raven_entry(void)
{
	static const WNDCLASSW blank;
	WNDCLASSW definition = blank;
	HWND first, second;
	MSG message;

	definition.lpfnWndProc = reader;
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpszClassName = L"raven.pen.reader";
	if (!RegisterClassW(&definition))
		return 1;
	definition.lpfnWndProc = simple;
	definition.lpszClassName = L"raven.pen.simple";
	if (!RegisterClassW(&definition))
		return 2;
	first = CreateWindowExW(0, L"raven.pen.reader", L"pen", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 64, 96, NULL, NULL, definition.hInstance, NULL);
	second = CreateWindowExW(0, L"raven.pen.simple", L"mouse", WS_CHILD | WS_VISIBLE, 0, 48, 64, 48, first, NULL, definition.hInstance, NULL);
	if (!first || !second)
		return 3;
	while (GetMessageW(&message, NULL, 0, 0) > 0)
		DispatchMessageW(&message);
	check(heard == 10, 100 + heard);
	check_device();
	DestroyWindow(first);
	return failed;
}
