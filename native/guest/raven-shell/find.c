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
