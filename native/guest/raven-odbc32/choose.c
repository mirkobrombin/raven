/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: the dialog in which the user chooses a data source when the program names none. */
#include "manager.h"
#include "dialog.h"

enum { LIST = 100, ROOM = 512 };

typedef struct {
	WCHAR *out;
	DWORD size;
} choice;

static void fill_list(HWND list)
{
	SQLHENV env;
	WCHAR name[SQL_MAX_DSN_LENGTH + 1], about[MAX_PATH];
	SQLUSMALLINT way = SQL_FETCH_FIRST;
	if (!SQL_SUCCEEDED(SQLAllocHandleStd(SQL_HANDLE_ENV, NULL, &env)))
		return;
	while (SQL_SUCCEEDED(SQLDataSourcesW(env, way, name, ARRAYSIZE(name), NULL, about, ARRAYSIZE(about), NULL))) {
		SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)name);
		way = SQL_FETCH_NEXT;
	}
	SQLFreeHandle(SQL_HANDLE_ENV, env);
	SendMessageW(list, LB_SETCURSEL, 0, 0);
}

static INT_PTR CALLBACK handle_dialog(HWND window, UINT message, WPARAM wide, LPARAM value)
{
	const HWND list = GetDlgItem(window, LIST);
	if (message == WM_INITDIALOG) {
		SetWindowLongPtrW(window, DWLP_USER, value);
		fill_list(list);
		EnableWindow(GetDlgItem(window, IDOK), SendMessageW(list, LB_GETCOUNT, 0, 0) > 0);
		return TRUE;
	}
	if (message == WM_COMMAND && (LOWORD(wide) == IDOK || (LOWORD(wide) == LIST && HIWORD(wide) == LBN_DBLCLK))) {
		const choice *const self = (const choice *)GetWindowLongPtrW(window, DWLP_USER);
		const LRESULT chosen = SendMessageW(list, LB_GETCURSEL, 0, 0);
		if (chosen >= 0 && SendMessageW(list, LB_GETTEXTLEN, chosen, 0) < (LRESULT)self->size) {
			SendMessageW(list, LB_GETTEXT, chosen, (LPARAM)self->out);
			EndDialog(window, IDOK);
		}
		return TRUE;
	}
	if (message == WM_COMMAND && LOWORD(wide) == IDCANCEL) {
		EndDialog(window, IDCANCEL);
		return TRUE;
	}
	return FALSE;
}

BOOL choose_source(HWND owner, WCHAR *out, DWORD size, BOOL *failed)
{
	DWORD room[ROOM / sizeof(DWORD)] = {0};
	DLGTEMPLATE *const dialog = (DLGTEMPLATE *)room;
	WORD *at;
	choice self = {out, size};
	INT_PTR result;
	at = begin_dialog(dialog, L"Select Data Source", 3, 200, 130);
	at = put_item(at, WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_SORT, 7, 7, 186, 92, LIST, DIALOG_LIST, L"");
	at = put_item(at, BS_DEFPUSHBUTTON, 89, 109, 50, 14, IDOK, DIALOG_BUTTON, L"OK");
	put_item(at, BS_PUSHBUTTON, 143, 109, 50, 14, IDCANCEL, DIALOG_BUTTON, L"Cancel");
	result = DialogBoxIndirectParamW(NULL, dialog, owner, handle_dialog, (LPARAM)&self);
	*failed = result <= 0;
	return result == IDOK;
}
