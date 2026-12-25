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

static BOOL agrees(const WCHAR *options, const WCHAR *name, BOOL otherwise)
{
	WCHAR *const text = option(options, name);
	const BOOL yes = !text ? otherwise : !lstrcmpiW(text, L"yes") || !lstrcmpiW(text, L"on") || !lstrcmpiW(text, L"1") || !lstrcmpiW(text, L"true");
	release_memory(text);
	return yes;
}

static BOOL register_frames(void)
{
	WNDCLASSW kind = {0, frame_proc, 0, 0, module, NULL, LoadCursorW(NULL, IDC_ARROW), (HBRUSH)(COLOR_WINDOW + 1), NULL, FRAME_CLASS};
	static BOOL done;
	if (done)
		return TRUE;
	RegisterClassW(&kind);
	kind.lpszClassName = PROGRAM_CLASS;
	RegisterClassW(&kind);
	return done = TRUE;
}

HRESULT show_dialog(HWND parent, const WCHAR *address, IMoniker *moniker, VARIANT *arguments, const WCHAR *options, VARIANT *result, BOOL modal, window **made)
{
	const HWND owner = parent ? GetAncestor(parent, GA_ROOT) : NULL;
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
	frame *const self = allocate(sizeof *self);
	document *page;
	RECT box = {0}, around;
	HWND handle;
	HRESULT status;
	int width, height;
	if (!self || !register_frames())
		return E_OUTOFMEMORY;
	if (!(page = self->page = document_create(NULL, NULL))) {
		release_memory(self);
		return E_OUTOFMEMORY;
	}
	self->owner = owner;
	self->modal = modal;
	if (arguments)
		VariantCopyInd(&page->view->dialog_arguments, arguments);
	if (agrees(options, L"resizable", FALSE))
		style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
	/* The size of a dialog is that of its whole window; the size window.open is given is that of the page. */
	box.right = measure(options, L"dialogWidth", L"width", 400);
	box.bottom = measure(options, L"dialogHeight", L"height", 400);
	if (!modal && !made)
		AdjustWindowRectEx(&box, style, FALSE, 0);
	width = max(box.right - box.left, 100);
	height = max(box.bottom - box.top, 100);
	if (!owner || !GetWindowRect(owner, &around) || !agrees(options, L"center", TRUE))
		SystemParametersInfoW(SPI_GETWORKAREA, 0, &around, 0);
	handle = CreateWindowExW(modal ? WS_EX_DLGMODALFRAME : 0, FRAME_CLASS, L"", style, measure(options, L"dialogLeft", L"left", (around.left + around.right - width) / 2),
		measure(options, L"dialogTop", L"top", (around.top + around.bottom - height) / 2), width, height, owner, NULL, module, NULL);
	if (!handle) {
		object_drop(&page->base.base);
		release_memory(self);
		return HRESULT_FROM_WIN32(GetLastError());
	}
	SetWindowLongPtrW(handle, GWLP_USERDATA, (LONG_PTR)self);
	page->view->dialog = handle;
	object_add(&page->base.base);
	status = moniker ? load_moniker(page, moniker, NULL) : load_address(page, address, NULL);
	ShowWindow(handle, SW_SHOW);
	SendMessageW(handle, WM_SIZE, SIZE_RESTORED, 0);
	if (modal) {
		MSG message;
		const BOOL enabled = owner && IsWindowEnabled(owner);
		if (owner)
			EnableWindow(owner, FALSE);
		while (!self->done && GetMessageW(&message, NULL, 0, 0) > 0) {
			if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE && (message.hwnd == handle || IsChild(handle, message.hwnd))) {
				PostMessageW(handle, WM_CLOSE, 0, 0);
				continue;
			}
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		/* The end of the thread's own loop is told again to that loop. */
		if (!self->done) {
			PostQuitMessage((int)message.wParam);
			DestroyWindow(handle);
		}
		if (enabled)
			EnableWindow(owner, TRUE);
		if (owner)
			SetActiveWindow(owner);
		if (result)
			VariantCopy(result, &page->view->result);
		object_drop(&page->base.base);
		release_memory(self);
	} else if (made && (*made = page->view)) {
		object_add(&page->view->base);
	}
	object_drop(&page->base.base);
	return status;
}

/* ---- HTML applications ---- */

static node *application(document *page)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (is_tag(one, L"hta:application"))
			return one;
	return NULL;
}

static BOOL says(const node *one, const WCHAR *name, const WCHAR *value)
{
	const WCHAR *const own = one ? attribute_of(one, name) : NULL;
	return own && !lstrcmpiW(own, value);
}

/* The first word of a command line, with what may be around it, and the rest. */
static WCHAR *first_word(const WCHAR **line)
{
	const WCHAR *at = *line + StrSpnW(*line, L" \t");
	const BOOL quoted = *at == '"';
	const int length = StrCSpnW(at += quoted, quoted ? L"\"" : L" \t");
	WCHAR *const made = copy_part(at, length);
	*line = at + length + (quoted && at[length]);
	return made;
}

int run_application(const WCHAR *line, int show)
{
	const WCHAR *rest = line + StrSpnW(line, L" \t");
	const BOOL script = !StrCmpNIW(rest, L"javascript:", 11) || !StrCmpNIW(rest, L"vbscript:", 9) || !StrCmpNIW(rest, L"\"javascript:", 12) ||
		!StrCmpNIW(rest, L"\"vbscript:", 10);
	WCHAR *const word = script ? NULL : first_word(&rest);
	WCHAR *address = NULL, *title;
	DWORD size = 0, style = WS_OVERLAPPEDWINDOW, length = 2100;
	BYTE *bytes = NULL;
	WCHAR *text = NULL;
	frame self = {0};
	document *page;
	HWND handle;
	node *own;
	MSG message;
	if (!script && (!word || !*word))
		return 1;
	if (!register_frames() || !(page = self.page = document_create(NULL, NULL)))
		return 1;
	self.program = TRUE;
	page->trusted = TRUE;
	if (script) {
		address = copy_text(L"about:blank");
		text = copy_text(L"<html><head></head><body></body></html>");
	} else {
		if (PathIsURLW(word)) {
			address = copy_text(word);
		} else if ((address = allocate(length * sizeof *address))) {
			WCHAR whole[MAX_PATH];
			if (!GetFullPathNameW(word, ARRAYSIZE(whole), whole, NULL) || FAILED(UrlCreateFromPathW(whole, address, &length, 0)))
				lstrcpynW(address, word, 2100);
		}
		if (address && (bytes = fetch(address, &size, NULL)))
			text = decode_text(bytes, size, NULL, &page->code_page);
		if (!text) {
			WCHAR said[600];
			wnsprintfW(said, ARRAYSIZE(said), L"File %s not found.", word);
			MessageBoxW(NULL, said, L"HTML Application", MB_OK | MB_ICONERROR);
			release_memory(address);
			release_memory(word);
			object_drop(&page->base.base);
			return 1;
		}
	}
	/* The window is there before the scripts run, which move it and write its title. */
	handle = CreateWindowExW(0, PROGRAM_CLASS, L"", style, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, module, NULL);
	if (!handle)
		return 1;
	SetWindowLongPtrW(handle, GWLP_USERDATA, (LONG_PTR)&self);
	page->view->dialog = handle;
	object_add(&page->base.base);
	/* What the element of the application says is known from the markup, whose scripts come later. */
	{
		document *const sketch = document_create(NULL, NULL);
		if (sketch) {
			parse_into(&sketch->base, NULL, text, TRUE);
			own = application(sketch);
			if (says(own, L"caption", L"no"))
				style &= ~(DWORD)WS_CAPTION;
			if (says(own, L"sysmenu", L"no"))
				style &= ~(DWORD)WS_SYSMENU;
			if (says(own, L"maximizebutton", L"no"))
				style &= ~(DWORD)WS_MAXIMIZEBOX;
			if (says(own, L"minimizebutton", L"no"))
				style &= ~(DWORD)WS_MINIMIZEBOX;
			if (says(own, L"border", L"none"))
				style = WS_POPUP;
			else if (says(own, L"border", L"dialog") || says(own, L"border", L"thin"))
				style &= ~(DWORD)WS_THICKFRAME;
			SetWindowLongW(handle, GWL_STYLE, (LONG)style);
			if (says(own, L"showintaskbar", L"no"))
				SetWindowLongW(handle, GWL_EXSTYLE, WS_EX_TOOLWINDOW);
			SetWindowPos(handle, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
			if (says(own, L"windowstate", L"maximize"))
				show = SW_SHOWMAXIMIZED;
			else if (says(own, L"windowstate", L"minimize"))
				show = SW_SHOWMINIMIZED;
			object_drop(&sketch->base.base);
		}
	}
	page->command_line = line;
	SendMessageW(handle, WM_SIZE, SIZE_RESTORED, 0);
	load_text(page, text, address);
	if (script) {
		const BOOL quoted = *rest == '"', visual = rest[quoted] == 'v' || rest[quoted] == 'V';
		WCHAR *const code = copy_text(rest + quoted + (visual ? 9 : 11));
		if (code && quoted && *code && code[lstrlenW(code) - 1] == '"')
			code[lstrlenW(code) - 1] = 0;
		if (code)
			run_script(page, visual ? L"VBScript" : L"JScript", code, 0);
		release_memory(code);
	}
	if (!self.done && !page->view->closed) {
		VARIANT name;
		if (SUCCEEDED(object_read_name(&page->base.base, L"title", &name))) {
			title = name.bstrVal;
			SetWindowTextW(handle, title && *title ? title : address);
			VariantClear(&name);
		}
		ShowWindow(handle, show);
		SetForegroundWindow(handle);
	}
	message.wParam = 0;
	while (GetMessageW(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	object_drop(&page->base.base);
	object_drop(&page->base.base);
	release_memory(text);
	release_memory(bytes);
	release_memory(address);
	release_memory(word);
	return (int)message.wParam;
}
