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

void close_window(shower *self)
{
	if (self->own)
		PostMessageW(self->own, WM_LEAVE, 0, 0);
	if (self->thread) {
		wait_answering(self->thread);
		CloseHandle(self->thread);
	}
	if (self->made)
		CloseHandle(self->made);
	self->own = NULL;
	self->thread = self->made = NULL;
}

/* ---- IVideoWindow ---- */

FACE_OF(shower, IVideoWindow, window, query_shower, reference_shower, release_shower)
NO_DISPATCH(IVideoWindow, window)

/* The renderer's window, or the answer of a call that comes without one. */
#define WINDOW_OF(self) of_window(self)->own; \
	if (!window) \
		return VFW_E_NOT_CONNECTED

static HRESULT WINAPI window_put_caption(IVideoWindow *self, BSTR text)
{
	const HWND window = WINDOW_OF(self);
	return SetWindowTextW(window, text) ? S_OK : E_FAIL;
}

static HRESULT WINAPI window_caption(IVideoWindow *self, BSTR *out)
{
	const HWND window = WINDOW_OF(self);
	WCHAR text[256];
	if (!out)
		return E_POINTER;
	GetWindowTextW(window, text, ARRAYSIZE(text));
	return (*out = SysAllocString(text)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT set_style(HWND window, int which, LONG style)
{
	SetWindowLongW(window, which, style);
	SetWindowPos(window, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
	return S_OK;
}

static HRESULT WINAPI window_put_style(IVideoWindow *self, LONG style)
{
	const HWND window = WINDOW_OF(self);
	/* Whether the window can be seen is another property. */
	if (style & (WS_DISABLED | WS_HSCROLL | WS_VSCROLL | WS_MAXIMIZE | WS_MINIMIZE))
		return E_INVALIDARG;
	return set_style(window, GWL_STYLE, (style & ~WS_VISIBLE) | (GetWindowLongW(window, GWL_STYLE) & WS_VISIBLE));
}

static HRESULT WINAPI window_style(IVideoWindow *self, LONG *out)
{
	const HWND window = WINDOW_OF(self);
	return out ? (*out = GetWindowLongW(window, GWL_STYLE), S_OK) : E_POINTER;
}

static HRESULT WINAPI window_put_style_ex(IVideoWindow *self, LONG style)
{
	const HWND window = WINDOW_OF(self);
	return set_style(window, GWL_EXSTYLE, style);
}

static HRESULT WINAPI window_style_ex(IVideoWindow *self, LONG *out)
{
	const HWND window = WINDOW_OF(self);
	return out ? (*out = GetWindowLongW(window, GWL_EXSTYLE), S_OK) : E_POINTER;
}

static HRESULT WINAPI window_put_auto(IVideoWindow *self, LONG on)
{
	of_window(self)->auto_show = on != OAFALSE;
	return S_OK;
}

static HRESULT WINAPI window_auto(IVideoWindow *self, LONG *out) { return out ? (*out = of_window(self)->auto_show ? OATRUE : OAFALSE, S_OK) : E_POINTER; }

static HRESULT WINAPI window_put_state(IVideoWindow *self, LONG state)
{
	const HWND window = WINDOW_OF(self);
	ShowWindow(window, state);
	return S_OK;
}

static HRESULT WINAPI window_state(IVideoWindow *self, LONG *out)
{
	const HWND window = WINDOW_OF(self);
	return out ? (*out = !IsWindowVisible(window) ? SW_HIDE : IsIconic(window) ? SW_SHOWMINIMIZED : IsZoomed(window) ? SW_SHOWMAXIMIZED : SW_SHOW, S_OK) : E_POINTER;
}

static HRESULT WINAPI window_put_palette(IVideoWindow *self, LONG on) { return (void)self, (void)on, S_OK; }
static HRESULT WINAPI window_palette(IVideoWindow *self, LONG *out) { return (void)self, out ? (*out = OAFALSE, S_OK) : E_POINTER; }

static HRESULT WINAPI window_put_visible(IVideoWindow *self, LONG on)
{
	const HWND window = WINDOW_OF(self);
	ShowWindow(window, on ? SW_SHOW : SW_HIDE);
	return S_OK;
}

static HRESULT WINAPI window_visible(IVideoWindow *self, LONG *out)
{
	const HWND window = WINDOW_OF(self);
	return out ? (*out = IsWindowVisible(window) ? OATRUE : OAFALSE, S_OK) : E_POINTER;
}

/* Where the window is, in what it lies in. */
static RECT place_of(HWND window)
{
	const HWND parent = GetAncestor(window, GA_PARENT);
	RECT place;
	GetWindowRect(window, &place);
	if (GetWindowLongW(window, GWL_STYLE) & WS_CHILD)
		MapWindowPoints(NULL, parent, (POINT *)&place, 2);
	return place;
}

static HRESULT WINAPI window_place(IVideoWindow *self, LONG left, LONG top, LONG width, LONG height)
{
	const HWND window = WINDOW_OF(self);
	return SetWindowPos(window, NULL, left, top, width, height, SWP_NOZORDER | SWP_NOACTIVATE) ? S_OK : E_FAIL;
}

static HRESULT WINAPI window_where(IVideoWindow *self, LONG *left, LONG *top, LONG *width, LONG *height)
{
	const HWND window = WINDOW_OF(self);
	const RECT place = place_of(window);
	if (!left || !top || !width || !height)
		return E_POINTER;
	*left = place.left;
	*top = place.top;
	*width = place.right - place.left;
	*height = place.bottom - place.top;
	return S_OK;
}

#define SIDE(name, read, left, top, width, height) \
static HRESULT WINAPI window_put_##name(IVideoWindow *self, LONG value) \
{ \
	const HWND window = WINDOW_OF(self); \
	const RECT place = place_of(window); \
	return window_place(self, left, top, width, height); \
} \
static HRESULT WINAPI window_##name(IVideoWindow *self, LONG *out) \
{ \
	const HWND window = WINDOW_OF(self); \
	const RECT place = place_of(window); \
	return out ? (*out = read, S_OK) : E_POINTER; \
}
SIDE(left, place.left, value, place.top, place.right - place.left, place.bottom - place.top)
SIDE(width, place.right - place.left, place.left, place.top, value, place.bottom - place.top)
SIDE(top, place.top, place.left, value, place.right - place.left, place.bottom - place.top)
SIDE(height, place.bottom - place.top, place.left, place.top, place.right - place.left, value)

static HRESULT WINAPI window_put_owner(IVideoWindow *self, OAHWND owner)
{
	const HWND window = WINDOW_OF(self);
	shower *const mine = of_window(self);
	mine->owner = (HWND)owner;
	SetParent(window, mine->owner);
	return S_OK;
}

static HRESULT WINAPI window_owner(IVideoWindow *self, OAHWND *out) { return out ? (*out = (OAHWND)of_window(self)->owner, S_OK) : E_POINTER; }

static HRESULT WINAPI window_put_drain(IVideoWindow *self, OAHWND drain)
{
	of_window(self)->drain = (HWND)drain;
	return S_OK;
}

static HRESULT WINAPI window_drain(IVideoWindow *self, OAHWND *out) { return out ? (*out = (OAHWND)of_window(self)->drain, S_OK) : E_POINTER; }
static HRESULT WINAPI window_border(IVideoWindow *self, LONG *out) { return out ? (*out = of_window(self)->border, S_OK) : E_POINTER; }

static HRESULT WINAPI window_put_border(IVideoWindow *self, LONG colour)
{
	const HWND window = WINDOW_OF(self);
	of_window(self)->border = colour;
	InvalidateRect(window, NULL, FALSE);
	return S_OK;
}

static HRESULT WINAPI window_full(IVideoWindow *self, LONG *out) { return out ? (*out = of_window(self)->full_screen ? OATRUE : OAFALSE, S_OK) : E_POINTER; }
