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

HWND show_popup(HWND caller, const HH_POPUP *about, const WCHAR *text)
{
	static BOOL registered;
	popup *const self = allocate(sizeof *self);
	const HDC dc = GetDC(NULL);
	MONITORINFO screen = {sizeof screen};
	RECT box = {0};
	POINT at = about->pt;
	HGDIOBJ before;
	HWND handle;
	int width, height;
	if (!self) {
		ReleaseDC(NULL, dc);
		return NULL;
	}
	if (!registered) {
		WNDCLASSW kind = {CS_DROPSHADOW, popup_proc, 0, 0, module, NULL, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), NULL, NULL, POPUP_CLASS};
		registered = RegisterClassW(&kind) != 0;
	}
	self->text = copy_text(text ? text : L"");
	self->font = font_of(about->pszFont, dc);
	self->ink = about->clrForeground == (COLORREF)-1 ? GetSysColor(COLOR_INFOTEXT) : about->clrForeground;
	self->paper = about->clrBackground == (COLORREF)-1 ? GetSysColor(COLOR_INFOBK) : about->clrBackground;
	self->margins = about->rcMargins;
	if (self->margins.left < 0)
		self->margins.left = 6;
	if (self->margins.top < 0)
		self->margins.top = 6;
	if (self->margins.right < 0)
		self->margins.right = 6;
	if (self->margins.bottom < 0)
		self->margins.bottom = 6;
	before = SelectObject(dc, self->font);
	box.right = GetSystemMetrics(SM_CXSCREEN) / 3;
	DrawTextW(dc, self->text, -1, &box, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
	SelectObject(dc, before);
	ReleaseDC(NULL, dc);
	width = box.right + self->margins.left + self->margins.right + 2;
	height = box.bottom + self->margins.top + self->margins.bottom + 2;
	if (at.x == -1 && at.y == -1)
		GetCursorPos(&at);
	GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &screen);
	at.x = max(screen.rcWork.left, min(at.x - width / 2, screen.rcWork.right - width));
	at.y = max(screen.rcWork.top, min(at.y, screen.rcWork.bottom - height));
	handle = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, POPUP_CLASS, NULL, WS_POPUP | WS_BORDER, at.x, at.y, width, height, caller, NULL, module, NULL);
	if (!handle) {
		DeleteObject(self->font);
		release_memory(self->text);
		release_memory(self);
		return NULL;
	}
	SetWindowLongPtrW(handle, GWLP_USERDATA, (LONG_PTR)self);
	ShowWindow(handle, SW_SHOW);
	SetFocus(handle);
	return handle;
}

/* The file is of lines, with ".topic N" before each text; its lines run on until an empty one. */
WCHAR *popup_text(const book *one, const WCHAR *file, DWORD number)
{
	char *const bytes = read_part(one, file ? file : L"cshelp.txt", NULL);
	WCHAR *const text = bytes ? widen(bytes, -1, one->code_page) : NULL;
	WCHAR *found = NULL;
	const WCHAR *at = text;
	release_memory(bytes);
	while (at && *at) {
		const WCHAR *const line = at + StrCSpnW(at, L"\r\n");
		if (!StrCmpNIW(at, L".topic", 6)) {
			const WCHAR *const own = at + 6 + StrSpnW(at + 6, L" \t=");
			int value = 0;
			StrToIntExW(own, STIF_SUPPORT_HEX, &value);
			at = line + StrSpnW(line, L"\r\n");
			if ((DWORD)value == number) {
				const WCHAR *const next = StrStrIW(at, L"\n.topic");
				int length = next ? (int)(next - at) : lstrlenW(at);
				while (length && (at[length - 1] == '\r' || at[length - 1] == '\n' || at[length - 1] == ' '))
					--length;
				found = copy_part(at, length);
				break;
			}
		} else {
			at = line + StrSpnW(line, L"\r\n");
		}
	}
	release_memory(text);
	return found;
}
