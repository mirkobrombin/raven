/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: FindText and ReplaceText. The dialog stays open beside the program's window, which hears what is asked of it in
 * the registered message "commdlg_FindReplace" with the program's own structure, until the dialog is closed. */
#include "commdlg.h"

typedef struct FindDialog {
	/* The program's structure; in the ANSI form its strings are in the code page. */
	FINDREPLACEW *request;
	BOOL wide, replace;
	UINT message;
} FindDialog;

static FindDialog *dialog_of(HWND window) { return GetPropW(window, L"RavenFindDialog"); }

static void set_text(HWND window, int id, const FindDialog *dialog, const void *text)
{
	if (!text)
		return;
	if (dialog->wide)
		SetDlgItemTextW(window, id, text);
	else
		SetDlgItemTextA(window, id, text);
}

/* An option of the dialog: hidden or greyed as the program asks, checked as it starts. */
static void set_option(HWND window, int id, DWORD flags, DWORD hidden, DWORD disabled, BOOL checked)
{
	const HWND control = GetDlgItem(window, id);
	if (!control)
		return;
	if (flags & hidden)
		ShowWindow(control, SW_HIDE);
	if (flags & disabled)
		EnableWindow(control, FALSE);
	CheckDlgButton(window, id, checked ? BST_CHECKED : BST_UNCHECKED);
}

/* There is nothing to look for in an empty field. */
static void enable_buttons(HWND window)
{
	const BOOL any = GetWindowTextLengthW(GetDlgItem(window, edt1)) > 0;
	static const int buttons[] = {IDOK, psh1, psh2};
	for (int index = 0; index < 3; ++index)
		if (GetDlgItem(window, buttons[index]))
			EnableWindow(GetDlgItem(window, buttons[index]), any);
}

static void start(HWND window, FindDialog *dialog)
{
	const FINDREPLACEW *request = dialog->request;
	const DWORD flags = request->Flags;
	SetPropW(window, L"RavenFindDialog", dialog);
	SendDlgItemMessageW(window, edt1, EM_LIMITTEXT, request->wFindWhatLen - 1, 0);
	set_text(window, edt1, dialog, request->lpstrFindWhat);
	if (dialog->replace) {
		SendDlgItemMessageW(window, edt2, EM_LIMITTEXT, request->wReplaceWithLen - 1, 0);
		set_text(window, edt2, dialog, request->lpstrReplaceWith);
	}
	set_option(window, chx1, flags, FR_HIDEWHOLEWORD, FR_NOWHOLEWORD, (flags & FR_WHOLEWORD) != 0);
	set_option(window, chx2, flags, FR_HIDEMATCHCASE, FR_NOMATCHCASE, (flags & FR_MATCHCASE) != 0);
	if (!dialog->replace) {
		set_option(window, grp1, flags, FR_HIDEUPDOWN, FR_NOUPDOWN, FALSE);
		set_option(window, rad1, flags, FR_HIDEUPDOWN, FR_NOUPDOWN, !(flags & FR_DOWN));
		set_option(window, rad2, flags, FR_HIDEUPDOWN, FR_NOUPDOWN, (flags & FR_DOWN) != 0);
	}
	if (!(flags & FR_SHOWHELP) && GetDlgItem(window, pshHelp))
		ShowWindow(GetDlgItem(window, pshHelp), SW_HIDE);
	enable_buttons(window);
}

/* Tells the program what the dialog holds and which button was pressed. */
static void tell(HWND window, FindDialog *dialog, DWORD action)
{
	FINDREPLACEW *request = dialog->request;
	request->Flags &= ~(DWORD)(FR_FINDNEXT | FR_REPLACE | FR_REPLACEALL | FR_DIALOGTERM | FR_WHOLEWORD | FR_MATCHCASE | (dialog->replace ? 0 : FR_DOWN));
	request->Flags |= action | (IsDlgButtonChecked(window, chx1) == BST_CHECKED ? FR_WHOLEWORD : 0) |
		(IsDlgButtonChecked(window, chx2) == BST_CHECKED ? FR_MATCHCASE : 0) | (dialog->replace || IsDlgButtonChecked(window, rad2) == BST_CHECKED ? FR_DOWN : 0);
	if (action != FR_DIALOGTERM) {
		if (dialog->wide)
			GetDlgItemTextW(window, edt1, request->lpstrFindWhat, request->wFindWhatLen);
		else
			GetDlgItemTextA(window, edt1, (char *)request->lpstrFindWhat, request->wFindWhatLen);
		if (dialog->replace && dialog->wide)
			GetDlgItemTextW(window, edt2, request->lpstrReplaceWith, request->wReplaceWithLen);
		else if (dialog->replace)
			GetDlgItemTextA(window, edt2, (char *)request->lpstrReplaceWith, request->wReplaceWithLen);
	}
	SendMessageW(request->hwndOwner, dialog->message, 0, (LPARAM)request);
}

static BOOL command(HWND window, FindDialog *dialog, int id, int code)
{
	switch (id) {
	case IDOK:
		tell(window, dialog, FR_FINDNEXT);
		return TRUE;
	case psh1:
	case psh2:
		if (dialog->replace)
			tell(window, dialog, id == psh1 ? FR_REPLACE : FR_REPLACEALL);
		return dialog->replace;
	case IDCANCEL:
		tell(window, dialog, FR_DIALOGTERM);
		DestroyWindow(window);
		return TRUE;
	case pshHelp:
		ask_help(window, dialog->request->hwndOwner, dialog->request);
		return TRUE;
	case edt1:
		if (code == EN_CHANGE)
			enable_buttons(window);
		return FALSE;
	}
	return FALSE;
}

static INT_PTR CALLBACK find_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	FindDialog *dialog = dialog_of(window);
	if (message == WM_INITDIALOG) {
		dialog = (FindDialog *)lparam;
		start(window, dialog);
	}
	if (!dialog)
		return FALSE;
	if (dialog->request->Flags & FR_ENABLEHOOK && message != WM_NCDESTROY) {
		const INT_PTR answer = (INT_PTR)dialog->request->lpfnHook(window, message, wparam, message == WM_INITDIALOG ? (LPARAM)dialog->request : lparam);
		if (answer || message == WM_INITDIALOG)
			return answer;
	}
	switch (message) {
	case WM_INITDIALOG:
		return TRUE;
	case WM_COMMAND:
		return command(window, dialog, LOWORD(wparam), HIWORD(wparam));
	case WM_NCDESTROY:
		RemovePropW(window, L"RavenFindDialog");
		FREE(dialog);
		return FALSE;
	}
	return FALSE;
}

static void lay_out(Template *made, BOOL replace)
{
	const DWORD edit = ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP | WS_GROUP, button = BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP;
	const short options = replace ? 46 : 26, width = replace ? 230 : 236;
	template_begin(made, replace ? L"Replace" : L"Find", width, replace ? 94 : 62);
	template_item(made, CLASS_STATIC, L"Fi&nd what:", 0xffff, SS_LEFT, 4, 9, 48, 8);
	template_item(made, CLASS_EDIT, L"", edt1, edit, replace ? 54 : 47, 7, replace ? 114 : 128, 12);
	if (replace) {
		template_item(made, CLASS_STATIC, L"Re&place with:", 0xffff, SS_LEFT, 4, 26, 48, 8);
		template_item(made, CLASS_EDIT, L"", edt2, edit, 54, 24, 114, 12);
	}
	template_item(made, CLASS_BUTTON, L"Match &whole word only", chx1, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, 4, options, 100, 12);
	template_item(made, CLASS_BUTTON, L"Match &case", chx2, BS_AUTOCHECKBOX | WS_TABSTOP, 4, options + 16, 64, 12);
	if (!replace) {
		template_item(made, CLASS_BUTTON, L"Direction", grp1, BS_GROUPBOX | WS_GROUP, 107, 26, 68, 28);
		template_item(made, CLASS_BUTTON, L"&Up", rad1, BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP, 111, 38, 25, 12);
		template_item(made, CLASS_BUTTON, L"&Down", rad2, BS_AUTORADIOBUTTON, 138, 38, 35, 12);
	}
	template_item(made, CLASS_BUTTON, L"&Find Next", IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP, width - 56, 4, 50, 14);
	if (replace) {
		template_item(made, CLASS_BUTTON, L"&Replace", psh1, button, width - 56, 21, 50, 14);
		template_item(made, CLASS_BUTTON, L"Replace &All", psh2, button, width - 56, 38, 50, 14);
	}
	template_item(made, CLASS_BUTTON, L"Cancel", IDCANCEL, button, width - 56, replace ? 55 : 21, 50, 14);
	template_item(made, CLASS_BUTTON, L"&Help", pshHelp, button, width - 56, replace ? 74 : 42, 50, 14);
}

static HWND show_find(FINDREPLACEW *request, BOOL wide, BOOL replace)
{
	Template made;
	const DLGTEMPLATE *shown = (const DLGTEMPLATE *)made.words;
	if (!request || request->lStructSize != sizeof *request)
		return dialog_failure(CDERR_STRUCTSIZE), NULL;
	if (!IsWindow(request->hwndOwner) || !request->lpstrFindWhat || (replace && !request->lpstrReplaceWith))
		return dialog_failure(CDERR_DIALOGFAILURE), NULL;
	if (!request->wFindWhatLen || (replace && !request->wReplaceWithLen))
		return dialog_failure(FRERR_BUFFERLENGTHZERO), NULL;
	if (request->Flags & FR_ENABLEHOOK && !request->lpfnHook)
		return dialog_failure(CDERR_NOHOOK), NULL;
	if (request->Flags & (FR_ENABLETEMPLATE | FR_ENABLETEMPLATEHANDLE)) {
		shown = program_template(request->hInstance, request->lpTemplateName, (request->Flags & FR_ENABLETEMPLATE) != 0, wide);
		if (!shown)
			return NULL;
	} else {
		lay_out(&made, replace);
	}
	FindDialog *dialog = ALLOC(sizeof *dialog);
	if (!dialog)
		return dialog_failure(CDERR_MEMALLOCFAILURE), NULL;
	*dialog = (FindDialog){request, wide, replace, RegisterWindowMessageW(FINDMSGSTRINGW)};
	set_dialog_error(0);
	/* From here on the window owns the dialog's state, and frees it as it goes. */
	const HWND window = CreateDialogIndirectParamW(GetModuleHandleW(NULL), shown, request->hwndOwner, find_proc, (LPARAM)dialog);
	if (!window)
		return dialog_failure(CDERR_DIALOGFAILURE), NULL;
	ShowWindow(window, SW_SHOW);
	return window;
}

/* Both forms hold the same fields; the character set of the strings differs. */
HWND WINAPI FindTextW(LPFINDREPLACEW request) { return show_find(request, TRUE, FALSE); }
HWND WINAPI FindTextA(LPFINDREPLACEA request) { return show_find((FINDREPLACEW *)request, FALSE, FALSE); }
HWND WINAPI ReplaceTextW(LPFINDREPLACEW request) { return show_find(request, TRUE, TRUE); }
HWND WINAPI ReplaceTextA(LPFINDREPLACEA request) { return show_find((FINDREPLACEW *)request, FALSE, TRUE); }
