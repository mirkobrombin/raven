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

/* TranslateMessage of a VK_PROCESSKEY: the messages that tell the window what the host composed. */
UINT WINAPI input_translate(HWND window, const host_update *update, made_message *out, UINT room)
{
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
