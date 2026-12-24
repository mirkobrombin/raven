/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbccp32 component: the administrator of data sources. */
#include "installer.h"
#include "../raven-odbc32/dialog.h"
#include <cpl.h>

enum { LIST = 100, ADD, REMOVE, CONFIGURE, ROOM = 1024 };

BOOL WINAPI SQLLoadDriverListBox(HWND list)
{
	WCHAR *const names = take_memory(32768 * sizeof(WCHAR)), *at;
	WORD size;
	if (!names)
		return FALSE;
	SendMessageW(list, LB_RESETCONTENT, 0, 0);
	if (SQLGetInstalledDriversW(names, 32767, &size))
		for (at = names; *at; at += lstrlenW(at) + 1)
			SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)at);
	free_memory(names);
	return TRUE;
}

BOOL WINAPI SQLLoadDataSourcesListBox(HWND list)
{
	WCHAR *const names = take_memory(32768 * sizeof(WCHAR)), *at;
	if (!names)
		return FALSE;
	SendMessageW(list, LB_RESETCONTENT, 0, 0);
	SQLGetPrivateProfileStringW(L"ODBC Data Sources", NULL, NULL, names, 32767, L"ODBC.INI");
	for (at = names; *at; at += lstrlenW(at) + 1)
		SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)at);
	free_memory(names);
	return TRUE;
}

static BOOL chosen_text(HWND window, WCHAR *out, int size)
{
	const HWND list = GetDlgItem(window, LIST);
	const LRESULT chosen = SendMessageW(list, LB_GETCURSEL, 0, 0);
	if (chosen < 0 || SendMessageW(list, LB_GETTEXTLEN, chosen, 0) >= size)
		return FALSE;
	SendMessageW(list, LB_GETTEXT, chosen, (LPARAM)out);
	return TRUE;
}

/* ---- choosing a driver ---- */

static WCHAR chosen_driver[256];

static INT_PTR CALLBACK handle_drivers(HWND window, UINT message, WPARAM wide, LPARAM value)
{
	(void)value;
	if (message == WM_INITDIALOG) {
		SQLLoadDriverListBox(GetDlgItem(window, LIST));
		SendDlgItemMessageW(window, LIST, LB_SETCURSEL, 0, 0);
		return TRUE;
	}
	if (message != WM_COMMAND)
		return FALSE;
	if (LOWORD(wide) == IDOK || (LOWORD(wide) == LIST && HIWORD(wide) == LBN_DBLCLK)) {
		if (chosen_text(window, chosen_driver, ARRAYSIZE(chosen_driver)))
			EndDialog(window, IDOK);
	} else if (LOWORD(wide) == IDCANCEL) {
		EndDialog(window, IDCANCEL);
	}
	return TRUE;
}

BOOL choose_driver(HWND owner, WCHAR *out, int size)
{
	DWORD room[ROOM / sizeof(DWORD)] = {0};
	DLGTEMPLATE *const dialog = (DLGTEMPLATE *)room;
	WORD *at = begin_dialog(dialog, L"Create New Data Source", 3, 220, 130);
	at = put_item(at, WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_SORT, 7, 7, 206, 92, LIST, DIALOG_LIST, L"");
	at = put_item(at, BS_DEFPUSHBUTTON, 109, 109, 50, 14, IDOK, DIALOG_BUTTON, L"Finish");
	put_item(at, BS_PUSHBUTTON, 163, 109, 50, 14, IDCANCEL, DIALOG_BUTTON, L"Cancel");
	if (DialogBoxIndirectParamW(this_library, dialog, owner, handle_drivers, 0) != IDOK)
		return FALSE;
	lstrcpynW(out, chosen_driver, size);
	return TRUE;
}

/* ---- the administrator ---- */
