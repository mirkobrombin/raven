/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the boxes a page asks the user with, the dialogs that are pages, and the windows of HTML applications. */
#include "page.h"
#include <commdlg.h>

#define FRAME_CLASS L"Internet Explorer_TridentDlgFrame"
#define PROGRAM_CLASS L"HTML Application Host Window Class"

/* ---- words ---- */

static HWND owner_of_page(document *page)
{
	while (page->outer)
		page = page->outer;
	return page->window ? GetAncestor(page->window, GA_ROOT) : page->view->dialog;
}

static int show_box(document *page, const WCHAR *text, UINT kind)
{
	IDocHostShowUI *shows;
	document *top = page;
	const WCHAR *const title = L"Windows Internet Explorer";
	LRESULT answer = 0;
	HRESULT status = E_FAIL;
	while (top->outer)
		top = top->outer;
	if (top->silent)
		return kind & MB_OKCANCEL ? IDCANCEL : IDOK;
	/* The program may show it its own way. */
	if (top->site && SUCCEEDED(IOleClientSite_QueryInterface(top->site, &IID_IDocHostShowUI, (void **)&shows))) {
		status = IDocHostShowUI_ShowMessage(shows, top->window, (LPOLESTR)(text ? text : L""), (LPOLESTR)title, kind, NULL, 0, &answer);
		IDocHostShowUI_Release(shows);
	}
	return status == S_OK ? (int)answer : MessageBoxW(owner_of_page(page), text ? text : L"", title, kind);
}

void show_message(document *page, const WCHAR *text) { show_box(page, text, MB_OK | MB_ICONEXCLAMATION); }
BOOL ask_question(document *page, const WCHAR *text) { return show_box(page, text, MB_OKCANCEL | MB_ICONQUESTION) == IDOK; }

WCHAR *ask_file(document *page)
{
	WCHAR *const path = allocate(MAX_PATH * 4 * sizeof *path);
	OPENFILENAMEW ask = {sizeof ask};
	if (!path)
		return NULL;
	ask.hwndOwner = owner_of_page(page);
	ask.lpstrFile = path;
	ask.nMaxFile = MAX_PATH * 4;
	ask.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
	if (GetOpenFileNameW(&ask))
		return path;
	release_memory(path);
	return NULL;
}

typedef struct {
	const WCHAR *text, *otherwise;
	BSTR answer;
} question;

enum { WORDS = 100, FIELD };

static INT_PTR CALLBACK question_proc(HWND dialog, UINT message, WPARAM word, LPARAM value)
{
	question *const asked = (question *)GetWindowLongPtrW(dialog, DWLP_USER);
	switch (message) {
	case WM_INITDIALOG:
		SetWindowLongPtrW(dialog, DWLP_USER, value);
		SetDlgItemTextW(dialog, WORDS, ((question *)value)->text);
		SetDlgItemTextW(dialog, FIELD, ((question *)value)->otherwise);
		SendDlgItemMessageW(dialog, FIELD, EM_SETSEL, 0, -1);
		SetFocus(GetDlgItem(dialog, FIELD));
		return FALSE;
	case WM_COMMAND:
		if (LOWORD(word) == IDOK) {
			const HWND field = GetDlgItem(dialog, FIELD);
			const int length = GetWindowTextLengthW(field);
			if ((asked->answer = SysAllocStringLen(NULL, length)))
				GetWindowTextW(field, asked->answer, length + 1);
		}
		if (LOWORD(word) == IDOK || LOWORD(word) == IDCANCEL)
			EndDialog(dialog, LOWORD(word));
		return TRUE;
	}
	return FALSE;
}

static WORD *put_words(WORD *at, const WCHAR *text)
{
	while ((*at++ = *text++))
		;
	return at;
}

static WORD *put_item(WORD *at, WORD id, WORD kind, DWORD style, short x, short y, short width, short height, const WCHAR *text)
{
	DLGITEMTEMPLATE *item;
	at = (WORD *)(((ULONG_PTR)at + 3) & ~(ULONG_PTR)3);
	item = (DLGITEMTEMPLATE *)at;
	item->style = style | WS_CHILD | WS_VISIBLE;
	item->dwExtendedStyle = 0;
	item->x = x;
	item->y = y;
	item->cx = width;
	item->cy = height;
	item->id = id;
	at = (WORD *)(item + 1);
	*at++ = 0xffff;
	*at++ = kind;
	at = put_words(at, text);
	*at++ = 0;
	return at;
}

BSTR ask_text(document *page, const WCHAR *text, const WCHAR *otherwise)
{
	enum { BUTTON = 0x80, EDIT = 0x81, STATIC = 0x82 };
	question asked = {text, otherwise};
	DWORD room[256] = {0};
	DLGTEMPLATE *const made = (DLGTEMPLATE *)room;
	WORD *at = (WORD *)(made + 1);
	made->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
	made->cdit = 4;
	made->cx = 230;
	made->cy = 80;
	*at++ = 0;
	*at++ = 0;
	at = put_words(at, L"Explorer User Prompt");
	*at++ = 8;
	at = put_words(at, L"MS Shell Dlg");
	at = put_item(at, WORDS, STATIC, SS_LEFT | SS_NOPREFIX, 7, 7, 160, 40, L"");
	at = put_item(at, FIELD, EDIT, ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 7, 58, 216, 14, L"");
	at = put_item(at, IDOK, BUTTON, BS_DEFPUSHBUTTON | WS_TABSTOP, 173, 7, 50, 14, L"OK");
	put_item(at, IDCANCEL, BUTTON, BS_PUSHBUTTON | WS_TABSTOP, 173, 25, 50, 14, L"Cancel");
	return DialogBoxIndirectParamW(module, made, owner_of_page(page), question_proc, (LPARAM)&asked) == IDOK ? asked.answer : NULL;
}

/* ---- windows with a page within ---- */

typedef struct {
	document *page;
	HWND owner;
	BOOL modal, program, done;
} frame;

static LRESULT CALLBACK frame_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	frame *const self = (frame *)GetWindowLongPtrW(handle, GWLP_USERDATA);
	RECT client;
	if (!self)
		return DefWindowProcW(handle, message, word, value);
	switch (message) {
	case WM_SIZE:
		GetClientRect(handle, &client);
		if (word != SIZE_MINIMIZED)
			show_view(self->page, handle, &client);
		return 0;
	case WM_SETFOCUS:
		if (self->page->window)
			SetFocus(self->page->window);
		return 0;
	case WM_ERASEBKGND:
		return 1;
	case WM_CLOSE:
		object_add(&self->page->base.base);
		if (fire_simple(&self->page->view->base, L"beforeunload")) {
			document *const page = self->page;
			page->view->closed = TRUE;
			clear_page(page, FALSE);
			/* The program's own window comes back before this one goes, or another would come to the front. */
			if (self->modal && self->owner)
				EnableWindow(self->owner, TRUE);
			DestroyWindow(handle);
			object_drop(&page->base.base);
			return 0;
		}
		object_drop(&self->page->base.base);
		return 0;
	case WM_NCDESTROY:
		SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
		self->page->view->dialog = NULL;
		self->done = TRUE;
		if (self->program)
			PostQuitMessage(0);
		if (!self->modal && !self->program) {
			object_drop(&self->page->base.base);
			release_memory(self);
		}
		return DefWindowProcW(handle, message, word, value);
	}
	return DefWindowProcW(handle, message, word, value);
}

/* The value of an option, among "dialogWidth:20em; center:no" or "width=300,height=200", or NULL. */
static WCHAR *option(const WCHAR *options, const WCHAR *name)
{
	const int own = lstrlenW(name);
	while (options && *options) {
		options += StrSpnW(options, L" \t;,");
		const int length = StrCSpnW(options, L" :=;,");
		const WCHAR *const after = options + length + StrSpnW(options + length, L" ");
		if (*after == ':' || *after == '=') {
			const WCHAR *const value = after + 1 + StrSpnW(after + 1, L" ");
			const int whole = StrCSpnW(value, L";,");
			if (length == own && !StrCmpNIW(options, name, own))
				return copy_part(value, whole);
			options = value + whole;
		} else {
			/* A name alone says yes. */
			if (length == own && !StrCmpNIW(options, name, own))
				return copy_text(L"yes");
			options = after;
			if (!length && *options)
				++options;
		}
	}
	return NULL;
}

static int measure(const WCHAR *options, const WCHAR *name, const WCHAR *other, int otherwise)
{
	WCHAR *text = option(options, name);
	int value, unit;
	if (!text && !(text = option(options, other)))
		return otherwise;
	value = StrToIntW(text);
	unit = StrStrIW(text, L"em") ? 16 : StrStrIW(text, L"in") ? 96 : 0;
	if (unit)
		value *= unit;
	else if (StrStrIW(text, L"cm"))
		value = MulDiv(value, 96 * 100, 254);
	else if (StrStrIW(text, L"mm"))
		value = MulDiv(value, 96 * 10, 254);
	else if (StrStrIW(text, L"pt"))
		value = MulDiv(value, 96, 72);
	release_memory(text);
	return value;
}
