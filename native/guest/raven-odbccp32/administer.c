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

/* What a click does to the chosen source, by the setup library of its driver. */
static void change_source(HWND window, WORD request)
{
	WCHAR source[SQL_MAX_DSN_LENGTH + 1], driver[256], attributes[SQL_MAX_DSN_LENGTH + 8] = {0};
	if (!chosen_text(window, source, ARRAYSIZE(source)))
		return;
	SQLGetPrivateProfileStringW(L"ODBC Data Sources", source, L"", driver, ARRAYSIZE(driver), L"ODBC.INI");
	lstrcpyW(attributes, L"DSN=");
	lstrcatW(attributes, source);
	/* A source whose driver is gone can still be removed. */
	if (!SQLConfigDataSourceW(window, request, driver, attributes) && request == ODBC_REMOVE_DSN)
		SQLRemoveDSNFromIniW(source);
	SQLLoadDataSourcesListBox(GetDlgItem(window, LIST));
}

static INT_PTR CALLBACK handle_sources(HWND window, UINT message, WPARAM wide, LPARAM value)
{
	(void)value;
	if (message == WM_INITDIALOG) {
		SQLLoadDataSourcesListBox(GetDlgItem(window, LIST));
		return TRUE;
	}
	if (message != WM_COMMAND)
		return FALSE;
	switch (LOWORD(wide)) {
	case ADD:
		SQLCreateDataSourceW(window, NULL);
		SQLLoadDataSourcesListBox(GetDlgItem(window, LIST));
		break;
	case REMOVE: change_source(window, ODBC_REMOVE_DSN); break;
	case CONFIGURE: change_source(window, ODBC_CONFIG_DSN); break;
	case LIST:
		if (HIWORD(wide) == LBN_DBLCLK)
			change_source(window, ODBC_CONFIG_DSN);
		break;
	case IDOK: case IDCANCEL: EndDialog(window, IDOK); break;
	}
	return TRUE;
}

BOOL WINAPI SQLManageDataSources(HWND owner)
{
	DWORD room[ROOM / sizeof(DWORD)] = {0};
	DLGTEMPLATE *const dialog = (DLGTEMPLATE *)room;
	WORD *at;
	clear_errors();
	if (!IsWindow(owner))
		return refuse(ODBC_ERROR_INVALID_HWND);
	at = begin_dialog(dialog, L"ODBC Data Source Administrator", 5, 270, 130);
	at = put_item(at, WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_SORT, 7, 7, 190, 116, LIST, DIALOG_LIST, L"");
	at = put_item(at, BS_PUSHBUTTON, 204, 7, 59, 14, ADD, DIALOG_BUTTON, L"A&dd...");
	at = put_item(at, BS_PUSHBUTTON, 204, 25, 59, 14, REMOVE, DIALOG_BUTTON, L"&Remove");
	at = put_item(at, BS_PUSHBUTTON, 204, 43, 59, 14, CONFIGURE, DIALOG_BUTTON, L"&Configure...");
	put_item(at, BS_DEFPUSHBUTTON, 204, 109, 59, 14, IDOK, DIALOG_BUTTON, L"Close");
	return DialogBoxIndirectParamW(this_library, dialog, owner, handle_sources, 0) > 0 || refuse(ODBC_ERROR_REQUEST_FAILED);
}

LONG CALLBACK ODBCCPlApplet(HWND window, UINT message, LPARAM first, LPARAM second)
{
	(void)first;
	switch (message) {
	case CPL_INIT: return TRUE;
	case CPL_GETCOUNT: return 1;
	case CPL_INQUIRE: ZeroMemory((void *)second, sizeof(CPLINFO)); return 0;
	case CPL_DBLCLK: SQLManageDataSources(window); return 0;
	}
	return 0;
}

/* Translators between code pages: none come with the system, so there is none to choose. */
BOOL WINAPI SQLGetTranslatorW(HWND owner, LPWSTR name, WORD room, WORD *length, LPWSTR path, WORD path_room, WORD *path_length, DWORD *option)
{
	(void)owner, (void)name, (void)room, (void)length, (void)path, (void)path_room, (void)path_length, (void)option;
	clear_errors();
	return refuse(ODBC_ERROR_COMPONENT_NOT_FOUND);
}

BOOL WINAPI SQLGetTranslator(HWND owner, LPSTR name, WORD room, WORD *length, LPSTR path, WORD path_room, WORD *path_length, DWORD *option)
{
	(void)name, (void)path;
	return SQLGetTranslatorW(owner, NULL, room, length, NULL, path_room, path_length, option);
}
