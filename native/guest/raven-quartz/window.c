/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the window of a video renderer, and what programs say about it. */
#include "video.h"

static const WCHAR class_name[] = L"VideoRenderer";

/* What the thread of the window is asked for; everything else reaches the window with the calls of the window manager. */
enum { WM_LEAVE = WM_APP + 1, WM_HIDE_CURSOR };

/* ---- the window itself ---- */

static BOOL is_input(UINT message)
{
	return (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || (message >= WM_KEYFIRST && message <= WM_KEYLAST);
}

static LRESULT CALLBACK handle(HWND window, UINT message, WPARAM first, LPARAM second)
{
	shower *const self = (shower *)GetWindowLongPtrW(window, GWLP_USERDATA);
	if (!self)
		return DefWindowProcW(window, message, first, second);
	if (self->drain && is_input(message)) {
		PostMessageW(self->drain, message, first, second);
		return 0;
	}
	switch (message) {
	case WM_PAINT: {
		PAINTSTRUCT area;
		const HDC to = BeginPaint(window, &area);
		draw(self, window, to);
		EndPaint(window, &area);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_SETCURSOR:
		if (self->cursor_hidden && LOWORD(second) == HTCLIENT) {
			SetCursor(NULL);
			return TRUE;
		}
		break;
	/* The graph hears that the program's user closed the window, and the window stays for the next run. */
	case WM_CLOSE:
		ShowWindow(window, SW_HIDE);
		tell_graph(&self->filter, EC_USERABORT, 0, 0);
		return 0;
	case WM_LEAVE:
		DestroyWindow(window);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(window, message, first, second);
}

static DWORD WINAPI show(void *argument)
{
	shower *const self = argument;
	WNDCLASSW class = {.lpfnWndProc = handle, .hInstance = GetModuleHandleW(NULL), .lpszClassName = class_name, .style = CS_DBLCLKS,
		.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW)};
	RECT size = {0, 0, self->width, self->height};
	MSG message;
	RegisterClassW(&class);
	AdjustWindowRect(&size, WS_OVERLAPPEDWINDOW, FALSE);
	self->own = CreateWindowExW(0, class_name, L"ActiveMovie Window", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left,
		size.bottom - size.top, NULL, NULL, class.hInstance, NULL);
	if (self->own)
		SetWindowLongPtrW(self->own, GWLP_USERDATA, (LONG_PTR)self);
	SetEvent(self->made);
	while (self->own && GetMessageW(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	return 0;
}

/* Waits for a thread that may send messages to windows of this one. */
static void wait_answering(HANDLE thread)
{
	while (MsgWaitForMultipleObjects(1, &thread, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) {
		MSG message;
		PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
	}
}

HRESULT open_window(shower *self)
{
	if (!(self->made = CreateEventW(NULL, TRUE, FALSE, NULL)))
		return HRESULT_FROM_WIN32(GetLastError());
	if ((self->thread = CreateThread(NULL, 0, show, self, 0, NULL)))
		wait_answering(self->made);
	return self->own ? S_OK : E_FAIL;
}
