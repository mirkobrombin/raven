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
