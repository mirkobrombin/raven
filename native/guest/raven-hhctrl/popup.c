/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: the small window with a line or two of help, which goes with the next click or key. */
#include "hhctrl.h"

#define POPUP_CLASS L"hh_popup"

typedef struct {
	WCHAR *text;
	HFONT font;
	COLORREF ink, paper;
	RECT margins;
} popup;

static LRESULT CALLBACK popup_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	popup *const self = (popup *)GetWindowLongPtrW(handle, GWLP_USERDATA);
	switch (message) {
	case WM_PAINT: {
		PAINTSTRUCT paint;
		const HDC dc = BeginPaint(handle, &paint);
		if (self) {
			const HGDIOBJ before = SelectObject(dc, self->font);
			const HBRUSH paper = CreateSolidBrush(self->paper);
			RECT box;
			GetClientRect(handle, &box);
			FillRect(dc, &box, paper);
			DeleteObject(paper);
			box.left += self->margins.left;
			box.top += self->margins.top;
			box.right -= self->margins.right;
			box.bottom -= self->margins.bottom;
			SetBkMode(dc, TRANSPARENT);
			SetTextColor(dc, self->ink);
			DrawTextW(dc, self->text, -1, &box, DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
			SelectObject(dc, before);
		}
		EndPaint(handle, &paint);
		return 0;
	}
	case WM_LBUTTONDOWN:
	case WM_RBUTTONDOWN:
	case WM_MBUTTONDOWN:
	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
	case WM_CLOSE:
		DestroyWindow(handle);
		return 0;
	case WM_ACTIVATE:
		if (LOWORD(word) == WA_INACTIVE)
			PostMessageW(handle, WM_CLOSE, 0, 0);
		return 0;
	case WM_NCDESTROY:
		if (self) {
			SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
			DeleteObject(self->font);
			release_memory(self->text);
			release_memory(self);
		}
		break;
	}
	return DefWindowProcW(handle, message, word, value);
}

/* A font as programs name it: "face, size, script, BOLD ITALIC UNDERLINE". */
static HFONT font_of(const WCHAR *text, HDC dc)
{
	LOGFONTW made = {0};
	NONCLIENTMETRICSW metrics = {sizeof metrics};
	SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0);
	made = metrics.lfStatusFont;
	if (text && *text) {
		const int length = StrCSpnW(text, L",");
		const WCHAR *rest = text + length;
		if (length)
			lstrcpynW(made.lfFaceName, text, min(length + 1, LF_FACESIZE));
		if (*rest == ',') {
			const int size = StrToIntW(rest + 1 + StrSpnW(rest + 1, L" "));
			if (size > 0)
				made.lfHeight = -MulDiv(size, GetDeviceCaps(dc, LOGPIXELSY), 72);
			made.lfCharSet = DEFAULT_CHARSET;
			made.lfWeight = StrStrIW(rest, L"BOLD") ? FW_BOLD : FW_NORMAL;
			made.lfItalic = StrStrIW(rest, L"ITALIC") != NULL;
			made.lfUnderline = StrStrIW(rest, L"UNDERLINE") != NULL;
		}
	}
	return CreateFontIndirectW(&made);
}
