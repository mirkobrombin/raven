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
