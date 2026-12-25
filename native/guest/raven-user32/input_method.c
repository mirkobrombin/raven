/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "input_private.h"
#include "user32_private.h"

#define PREVIEW_CLASS L"RavenComposition"
#define MARGIN 2

/* The messages of input methods: from WM_IME_STARTCOMPOSITION to WM_IME_COMPOSITION, and from WM_IME_SETCONTEXT to WM_IME_KEYUP. */
BOOL is_input_message(UINT message)
{
	return (message >= WM_IME_STARTCOMPOSITION && message <= WM_IME_KEYLAST) || (message >= WM_IME_SETCONTEXT && message <= WM_IME_KEYUP);
}

/* The text services, when a program uses them: they take what was composed for a document of theirs, and say where on the screen it stands. */
static input_service service;

VOID WINAPI RavenInputService(input_service given) { InterlockedExchangePointer((void **)&service, (void *)given); }

static BOOL give_to_service(HWND window, const host_update *update)
{
	const input_service own = service;
	RECT area = {0, 0, 0, 0};
	if (!own || !own(window, update, &area))
		return FALSE;
	if (area.bottom > area.top) {
		MapWindowPoints(NULL, window, (POINT *)&area, 2);
		RavenInputPlace(window, &area);
	}
	return TRUE;
}

/* TranslateMessage of a VK_PROCESSKEY: the messages that tell the window what the host composed. */
UINT WINAPI input_translate(HWND window, const host_update *update, made_message *out, UINT room)
{
	if (give_to_service(window, update))
		return 0;
	context *const self = context_of(ImmGetContext(window));
	thread_input *const mine = this_input(TRUE);
	if (!self || !mine || room < 3)
		return 0;
	mine->target = window;
	return change_text(self, update, out);
}

/* the default window */

static const composed_text *preview_text(thread_input *mine, context **from)
{
	*from = context_of(ImmGetContext(mine->target));
	return *from && (*from)->composing ? open_text(*from) : NULL;
}

static HFONT preview_font(const context *self, HWND window)
{
	HFONT font;
	if (self->has_font)
		return CreateFontIndirectW(&self->open.font);
	font = (HFONT)SendMessageW(window, WM_GETFONT, 0, 0);
	return font ? font : GetStockObject(DEFAULT_GUI_FONT);
}

static void paint_preview(HWND window)
{
	thread_input *const mine = this_input(FALSE);
	context *self = NULL;
	const composed_text *from = mine ? preview_text(mine, &self) : NULL;
	PAINTSTRUCT paint;
	const HDC dc = BeginPaint(window, &paint);
	RECT area;
	GetClientRect(window, &area);
	FillRect(dc, &area, GetSysColorBrush(COLOR_WINDOW));
	FrameRect(dc, &area, GetSysColorBrush(COLOR_WINDOWFRAME));
	if (from) {
		const HFONT font = preview_font(self, mine->target);
		const HGDIOBJ before = SelectObject(dc, font);
		const WCHAR *const text = (const WCHAR *)((const BYTE *)from + from->text);
		const BYTE *const attributes = (const BYTE *)from + from->attributes;
		DWORD at, end;
		int x = MARGIN;
		for (at = 0; at < from->text_length; at = end) {
			/* The part that is being converted stands out; everything is underlined. */
			const BOOL chosen = attributes[at] == 1;
			SIZE size;
			for (end = at + 1; end < from->text_length && attributes[end] == attributes[at]; ++end)
				;
			SetTextColor(dc, GetSysColor(chosen ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
			SetBkColor(dc, GetSysColor(chosen ? COLOR_HIGHLIGHT : COLOR_WINDOW));
			TextOutW(dc, x, MARGIN, text + at, end - at);
			GetTextExtentPoint32W(dc, text + at, end - at, &size);
			area.left = x;
			area.right = x + size.cx;
			area.top = MARGIN + size.cy - 1;
			area.bottom = area.top + 1;
			FillRect(dc, &area, GetSysColorBrush(COLOR_WINDOWTEXT));
			x += size.cx;
		}
		SelectObject(dc, before);
		if (self->has_font)
			DeleteObject(font);
		close_text(self);
	}
	EndPaint(window, &paint);
}

static LRESULT CALLBACK preview_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_PAINT) {
		paint_preview(window);
		return 0;
	}
	if (message == WM_MOUSEACTIVATE)
		return MA_NOACTIVATE;
	return DefWindowProcW(window, message, wparam, lparam);
}

static void end_preview(thread_input *mine)
{
	const HWND window = mine->preview;
	mine->preview = NULL;
	if (window && IsWindow(window))
		DestroyWindow(window);
}

/* Where the text begins on the screen: where the program said, or at its caret. */
static POINT preview_place(const context *self, HWND target)
{
	GUITHREADINFO info = {sizeof info};
	POINT place = {0, 0};
	if (self->open.form.dwStyle & (CFS_POINT | CFS_FORCE_POSITION | CFS_RECT)) {
		place = self->open.form.ptCurrentPos;
	} else if (GetGUIThreadInfo(GetCurrentThreadId(), &info) && info.hwndCaret) {
		place.x = info.rcCaret.left;
		place.y = info.rcCaret.top;
		target = info.hwndCaret;
	}
	ClientToScreen(target, &place);
	return place;
}

void place_preview(context *self)
{
	thread_input *const mine = this_input(FALSE);
	const composed_text *from;
	context *current;
	HGDIOBJ before;
	HFONT font;
	SIZE size;
	POINT place;
	HDC dc;
	if (!mine || !mine->window || mine->hidden || !IsWindow(mine->target) || self->open.window != mine->target)
		return;
	from = preview_text(mine, &current);
	if (!from || !from->text_length) {
		if (from)
			close_text(current);
		end_preview(mine);
		return;
	}
	dc = GetDC(mine->target);
	font = preview_font(self, mine->target);
	before = SelectObject(dc, font);
	GetTextExtentPoint32W(dc, (const WCHAR *)((const BYTE *)from + from->text), from->text_length, &size);
	SelectObject(dc, before);
	if (self->has_font)
		DeleteObject(font);
	ReleaseDC(mine->target, dc);
	close_text(current);
	place = preview_place(self, mine->target);
	place.x -= MARGIN;
	place.y -= MARGIN;
	size.cx += 2 * MARGIN;
	size.cy += 2 * MARGIN;
	if (!mine->preview || !IsWindow(mine->preview)) {
		const WNDCLASSW definition = {CS_SAVEBITS, preview_procedure, 0, 0, User32Instance, NULL, NULL, NULL, NULL, PREVIEW_CLASS};
		RegisterClassW(&definition);
		mine->preview = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, PREVIEW_CLASS, NULL, WS_POPUP | WS_DISABLED, place.x, place.y,
			size.cx, size.cy, GetAncestor(mine->target, GA_ROOT), NULL, User32Instance, NULL);
		ShowWindow(mine->preview, SW_SHOWNOACTIVATE);
	} else {
		SetWindowPos(mine->preview, NULL, place.x, place.y, size.cx, size.cy, SWP_NOACTIVATE | SWP_NOZORDER);
		InvalidateRect(mine->preview, NULL, FALSE);
	}
}

/* The settled text reaches the program as WM_IME_CHAR, which its DefWindowProc makes characters of. */
static void send_characters(thread_input *mine)
{
	const HWND target = mine->target;
	context *const self = context_of(ImmGetContext(target));
	const composed_text *from;
	WCHAR *text;
	DWORD length, at;
	const BOOL wide = IsWindowUnicode(target);
	if (!self)
		return;
	from = open_text(self);
	length = from->result_length;
	if ((text = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR))))
		CopyMemory(text, (const BYTE *)from + from->result, length * sizeof(WCHAR));
	close_text(self);
	for (at = 0; text && at < length && IsWindow(target); ++at) {
		char bytes[2] = {0, 0};
		if (wide)
			SendMessageW(target, WM_IME_CHAR, text[at], 1);
		else if (WideCharToMultiByte(CP_ACP, 0, text + at, 1, bytes, 2, NULL, NULL) == 2)
			SendMessageW(target, WM_IME_CHAR, MAKEWORD(bytes[1], bytes[0]), 1);
		else
			SendMessageW(target, WM_IME_CHAR, (BYTE)bytes[0], 1);
	}
	HeapFree(GetProcessHeap(), 0, text);
}

/* WM_IME_CONTROL: what a program asks the default window of the context of the window that has the focus. */
static LRESULT control(WPARAM what, LPARAM value)
{
	const HIMC given = ImmGetContext(GetFocus());
	const context *const self = context_of(given);
	POINT place;
	if (!self)
		return 1;
	switch (what) {
	case 1: return self->open.conversion;
	case 2: return !ImmSetConversionStatus(given, value, self->open.sentence);
	case 3: return self->open.sentence;
	case 4: return !ImmSetConversionStatus(given, self->open.conversion, value);
	case 5: return self->open.open;
	case 6: return !ImmSetOpenStatus(given, value);
	case IMC_GETCANDIDATEPOS: return !value || !ImmGetCandidateWindow(given, ((CANDIDATEFORM *)value)->dwIndex, (CANDIDATEFORM *)value);
	case IMC_SETCANDIDATEPOS: return !ImmSetCandidateWindow(given, (CANDIDATEFORM *)value);
	case IMC_GETCOMPOSITIONFONT: return !ImmGetCompositionFontW(given, (LOGFONTW *)value);
	case IMC_SETCOMPOSITIONFONT: return !ImmSetCompositionFontW(given, (LOGFONTW *)value);
	case IMC_GETCOMPOSITIONWINDOW: return !ImmGetCompositionWindow(given, (COMPOSITIONFORM *)value);
	case IMC_SETCOMPOSITIONWINDOW: return !ImmSetCompositionWindow(given, (COMPOSITIONFORM *)value);
	case IMC_GETSTATUSWINDOWPOS: return MAKELRESULT(self->open.status.x, self->open.status.y);
	case IMC_SETSTATUSWINDOWPOS:
		place.x = (short)LOWORD(value);
		place.y = (short)HIWORD(value);
		return !ImmSetStatusWindowPos(given, &place);
	}
	return 0;
}

LRESULT WINAPI RavenImeProcW(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	thread_input *const mine = this_input(FALSE);
	context *self;
	if (!mine || !is_input_message(message))
		return DefWindowProcW(window, message, wparam, lparam);
	switch (message) {
	case WM_IME_COMPOSITION:
		if (lparam & GCS_RESULTSTR)
			send_characters(mine);
		if ((self = context_of(ImmGetContext(mine->target))))
			place_preview(self);
		return 0;
	case WM_IME_ENDCOMPOSITION:
		end_preview(mine);
		return 0;
	case WM_IME_SETCONTEXT:
		mine->hidden = wparam && !(lparam & ISC_SHOWUICOMPOSITIONWINDOW);
		if (!wparam || mine->hidden)
			end_preview(mine);
		return 0;
	case WM_IME_CONTROL:
		return control(wparam, lparam);
	}
	return 0;
}

HWND WINAPI ImmGetDefaultIMEWnd(HWND window)
{
	thread_input *mine;
	if (window && GetWindowThreadProcessId(window, NULL) != GetCurrentThreadId())
		return NULL;
	if (!(mine = this_input(TRUE)))
		return NULL;
	if (!mine->window || !IsWindow(mine->window))
		mine->window = CreateWindowExW(0, L"IME", L"Default IME", WS_POPUP | WS_DISABLED | WS_CLIPSIBLINGS, 0, 0, 0, 0, NULL, NULL, User32Instance, NULL);
	return mine->window;
}

/* DefWindowProc for the messages of input methods. */
LRESULT WINAPI input_fallback(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	thread_input *const mine = this_input(FALSE);
	HWND shown;
	switch (message) {
	case WM_IME_CHAR:
		if (!IsWindowUnicode(window)) {
			const char bytes[2] = {HIBYTE(wparam) ? HIBYTE(wparam) : LOBYTE(wparam), LOBYTE(wparam)};
			WCHAR made;
			if (MultiByteToWideChar(CP_ACP, 0, bytes, HIBYTE(wparam) ? 2 : 1, &made, 1))
				wparam = made;
		}
		PostMessageW(window, WM_CHAR, wparam, 1);
		return 0;
	case WM_IME_KEYDOWN:
		PostMessageW(window, WM_KEYDOWN, wparam, lparam);
		return 0;
	case WM_IME_KEYUP:
		PostMessageW(window, WM_KEYUP, wparam, lparam);
		return 0;
	case WM_IME_REQUEST:
		return 0;
	case WM_IME_SETCONTEXT:
	case WM_IME_NOTIFY:
		/* Nothing to say to a window that does not exist yet. */
		if (!mine || !mine->window)
			return 0;
	}
	shown = ImmGetDefaultIMEWnd(window);
	return shown && shown != window ? SendMessageW(shown, message, wparam, lparam) : 0;
}

BOOL WINAPI ImmIsUIMessageW(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (!is_input_message(message) || message == WM_IME_CHAR || message == WM_IME_REQUEST || message == WM_IME_KEYDOWN || message == WM_IME_KEYUP ||
		message == WM_IME_CONTROL)
		return FALSE;
	if (window)
		SendMessageW(window, message, wparam, lparam);
	return TRUE;
}

BOOL WINAPI ImmIsUIMessageA(HWND window, UINT message, WPARAM wparam, LPARAM lparam) { return ImmIsUIMessageW(window, message, wparam, lparam); }
