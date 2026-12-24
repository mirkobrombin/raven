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

static HRESULT WINAPI window_put_full(IVideoWindow *self, LONG on)
{
	const HWND window = WINDOW_OF(self);
	shower *const mine = of_window(self);
	MONITORINFO monitor = {.cbSize = sizeof monitor};
	if (!on == !mine->full_screen)
		return S_FALSE;
	if (on) {
		GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
		mine->restored = place_of(window);
		mine->restored_style = GetWindowLongW(window, GWL_STYLE);
		SetParent(window, NULL);
		SetWindowLongW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
		SetWindowPos(window, HWND_TOPMOST, monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right - monitor.rcMonitor.left,
			monitor.rcMonitor.bottom - monitor.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
	} else {
		SetWindowLongW(window, GWL_STYLE, (LONG)mine->restored_style);
		SetParent(window, mine->owner);
		SetWindowPos(window, HWND_NOTOPMOST, mine->restored.left, mine->restored.top, mine->restored.right - mine->restored.left,
			mine->restored.bottom - mine->restored.top, SWP_FRAMECHANGED);
	}
	mine->full_screen = on != 0;
	return S_OK;
}

static HRESULT WINAPI window_foreground(IVideoWindow *self, LONG focus)
{
	const HWND window = WINDOW_OF(self);
	if (focus != OATRUE && focus != OAFALSE)
		return E_INVALIDARG;
	SetWindowPos(window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | (focus ? 0 : SWP_NOACTIVATE));
	if (focus)
		SetForegroundWindow(window);
	return S_OK;
}

/* What the owner hears and a child of it has to know. */
static HRESULT WINAPI window_notify(IVideoWindow *self, OAHWND owner, LONG message, LONG_PTR first, LONG_PTR second)
{
	const HWND window = WINDOW_OF(self);
	(void)owner;
	if (message == WM_ACTIVATEAPP || message == WM_PALETTECHANGED || message == WM_QUERYNEWPALETTE || message == WM_SYSCOLORCHANGE ||
		message == WM_DEVMODECHANGE || message == WM_DISPLAYCHANGE)
		PostMessageW(window, message, first, second);
	return S_OK;
}

static HRESULT picture_size_of(IVideoWindow *self, LONG *width, LONG *height)
{
	const shower *const mine = of_window(self);
	if (!width || !height)
		return E_POINTER;
	if (!mine->own)
		return VFW_E_NOT_CONNECTED;
	*width = mine->width;
	*height = mine->height;
	return S_OK;
}

static HRESULT WINAPI window_least(IVideoWindow *self, LONG *width, LONG *height) { return picture_size_of(self, width, height); }
static HRESULT WINAPI window_most(IVideoWindow *self, LONG *width, LONG *height) { return picture_size_of(self, width, height); }

static HRESULT WINAPI window_restored(IVideoWindow *self, LONG *left, LONG *top, LONG *width, LONG *height)
{
	const shower *const mine = of_window(self);
	if (!mine->full_screen)
		return window_where(self, left, top, width, height);
	*left = mine->restored.left;
	*top = mine->restored.top;
	*width = mine->restored.right - mine->restored.left;
	*height = mine->restored.bottom - mine->restored.top;
	return S_OK;
}

static HRESULT WINAPI window_hide_cursor(IVideoWindow *self, LONG hide)
{
	of_window(self)->cursor_hidden = hide != OAFALSE;
	return S_OK;
}

static HRESULT WINAPI window_cursor_hidden(IVideoWindow *self, LONG *out)
{
	return out ? (*out = of_window(self)->cursor_hidden ? OATRUE : OAFALSE, S_OK) : E_POINTER;
}

static IVideoWindowVtbl window_table = {window_query, window_reference, window_release, window_type_count, window_type, window_names, window_invoke,
	window_put_caption, window_caption, window_put_style, window_style, window_put_style_ex, window_style_ex, window_put_auto, window_auto, window_put_state,
	window_state, window_put_palette, window_palette, window_put_visible, window_visible, window_put_left, window_left, window_put_width, window_width,
	window_put_top, window_top, window_put_height, window_height, window_put_owner, window_owner, window_put_drain, window_drain, window_border,
	window_put_border, window_full, window_put_full, window_foreground, window_notify, window_place, window_where, window_least, window_most, window_restored,
	window_hide_cursor, window_cursor_hidden};

/* ---- IBasicVideo2 ---- */

FACE_OF(shower, IBasicVideo2, basic, query_shower, reference_shower, release_shower)
NO_DISPATCH(IBasicVideo2, basic)

static const VIDEOINFOHEADER *info_of(const shower *self)
{
	const pin *const input = self->filter.pins[0];
	return input->peer ? (const VIDEOINFOHEADER *)input->type.pbFormat : NULL;
}

#define ABOUT(name, kind, value) \
static HRESULT WINAPI basic_##name(IBasicVideo2 *self, kind *out) \
{ \
	const shower *const mine = of_basic(self); \
	const VIDEOINFOHEADER *const info = info_of(mine); \
	if (!out) \
		return E_POINTER; \
	if (!info) \
		return VFW_E_NOT_CONNECTED; \
	*out = value; \
	return S_OK; \
}
ABOUT(frame_time, REFTIME, info->AvgTimePerFrame / 10000000.0)
ABOUT(bits, LONG, info->dwBitRate)
ABOUT(errors, LONG, info->dwBitErrorRate)
ABOUT(width, LONG, mine->width)
ABOUT(height, LONG, mine->height)

/* The part of the picture that is shown, and the part of the window it goes to. */
static RECT place_in(const shower *self, BOOL source)
{
	RECT place = source ? self->source : self->target;
	if (IsRectEmpty(&place)) {
		if (source)
			SetRect(&place, 0, 0, self->width, self->height);
		else
			GetClientRect(self->own, &place);
	}
	return place;
}

static HRESULT set_place(shower *self, BOOL source, LONG left, LONG top, LONG width, LONG height)
{
	if (!info_of(self))
		return VFW_E_NOT_CONNECTED;
	if (width <= 0 || height <= 0 || (source && (left < 0 || top < 0 || left + width > self->width || top + height > self->height)))
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	SetRect(source ? &self->source : &self->target, left, top, left + width, top + height);
	LeaveCriticalSection(&self->lock);
	if (self->own)
		InvalidateRect(self->own, NULL, FALSE);
	return S_OK;
}

static HRESULT get_place(const shower *self, BOOL source, LONG *left, LONG *top, LONG *width, LONG *height)
{
	const RECT place = place_in(self, source);
	if (!left || !top || !width || !height)
		return E_POINTER;
	if (!info_of(self))
		return VFW_E_NOT_CONNECTED;
	*left = place.left;
	*top = place.top;
	*width = place.right - place.left;
	*height = place.bottom - place.top;
	return S_OK;
}

static HRESULT forget_place(shower *self, BOOL source)
{
	EnterCriticalSection(&self->lock);
	SetRectEmpty(source ? &self->source : &self->target);
	LeaveCriticalSection(&self->lock);
	if (self->own)
		InvalidateRect(self->own, NULL, FALSE);
	return S_OK;
}

#define PLACE_SIDE(name, source, read, left, top, width, height) \
static HRESULT WINAPI basic_put_##name(IBasicVideo2 *self, LONG value) \
{ \
	const RECT place = place_in(of_basic(self), source); \
	return set_place(of_basic(self), source, left, top, width, height); \
} \
static HRESULT WINAPI basic_##name(IBasicVideo2 *self, LONG *out) \
{ \
	const RECT place = place_in(of_basic(self), source); \
	return !out ? E_POINTER : !info_of(of_basic(self)) ? VFW_E_NOT_CONNECTED : (*out = read, S_OK); \
}
#define PLACE_SIDES(name, source) \
PLACE_SIDE(name##_left, source, place.left, value, place.top, place.right - place.left, place.bottom - place.top) \
PLACE_SIDE(name##_width, source, place.right - place.left, place.left, place.top, value, place.bottom - place.top) \
PLACE_SIDE(name##_top, source, place.top, place.left, value, place.right - place.left, place.bottom - place.top) \
PLACE_SIDE(name##_height, source, place.bottom - place.top, place.left, place.top, place.right - place.left, value) \
static HRESULT WINAPI basic_set_##name(IBasicVideo2 *self, LONG left, LONG top, LONG width, LONG height) \
{ \
	return set_place(of_basic(self), source, left, top, width, height); \
} \
static HRESULT WINAPI basic_get_##name(IBasicVideo2 *self, LONG *left, LONG *top, LONG *width, LONG *height) \
{ \
	return get_place(of_basic(self), source, left, top, width, height); \
} \
static HRESULT WINAPI basic_whole_##name(IBasicVideo2 *self) { return forget_place(of_basic(self), source); }
PLACE_SIDES(source, TRUE)
PLACE_SIDES(target, FALSE)

static HRESULT WINAPI basic_size(IBasicVideo2 *self, LONG *width, LONG *height)
{
	const HRESULT status = basic_width(self, width);
	return FAILED(status) ? status : basic_height(self, height);
}

static HRESULT WINAPI basic_colours(IBasicVideo2 *self, LONG first, LONG count, LONG *given, LONG *out)
{
	(void)self, (void)first, (void)count, (void)out;
	if (!given)
		return E_POINTER;
	*given = 0;
	return VFW_E_NO_PALETTE_AVAILABLE;
}

static HRESULT WINAPI basic_image(IBasicVideo2 *self, LONG *size, LONG *out) { return size ? pack_picture(of_basic(self), size, (BYTE *)out) : E_POINTER; }
static HRESULT WINAPI basic_whole_source_shown(IBasicVideo2 *self) { return IsRectEmpty(&of_basic(self)->source) ? S_OK : S_FALSE; }
static HRESULT WINAPI basic_whole_target_used(IBasicVideo2 *self) { return IsRectEmpty(&of_basic(self)->target) ? S_OK : S_FALSE; }

/* Only the longer type of format says how wide a pixel is. */
static HRESULT WINAPI basic_aspect(IBasicVideo2 *self, LONG *across, LONG *down)
{
	const pin *const input = of_basic(self)->filter.pins[0];
	const HRESULT status = basic_size(self, across, down);
	if (SUCCEEDED(status) && same(&input->type.formattype, &FORMAT_VideoInfo2)) {
		const VIDEOINFOHEADER2 *const info = (const VIDEOINFOHEADER2 *)input->type.pbFormat;
		if (info->dwPictAspectRatioX && info->dwPictAspectRatioY) {
			*across = info->dwPictAspectRatioX;
			*down = info->dwPictAspectRatioY;
		}
	}
	return status;
}

static IBasicVideo2Vtbl basic_table = {basic_query, basic_reference, basic_release, basic_type_count, basic_type, basic_names, basic_invoke, basic_frame_time,
	basic_bits, basic_errors, basic_width, basic_height, basic_put_source_left, basic_source_left, basic_put_source_width, basic_source_width,
	basic_put_source_top, basic_source_top, basic_put_source_height, basic_source_height, basic_put_target_left, basic_target_left, basic_put_target_width,
	basic_target_width, basic_put_target_top, basic_target_top, basic_put_target_height, basic_target_height, basic_set_source, basic_get_source,
	basic_whole_source, basic_set_target, basic_get_target, basic_whole_target, basic_size, basic_colours, basic_image, basic_whole_source_shown,
	basic_whole_target_used, basic_aspect};

void set_window_tables(shower *self)
{
	self->window.lpVtbl = &window_table;
	self->basic.lpVtbl = &basic_table;
}
