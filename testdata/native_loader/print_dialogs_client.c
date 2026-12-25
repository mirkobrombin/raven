/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The dialogs about printing with the printer "Office" of their prefix, driven by their hooks and callbacks: what they show at the start, what they
 * give back, and the errors they name. The exit code names the first check that failed. */
#define COBJMACROS
#include <windows.h>
#include <commdlg.h>
#include <cderr.h>
#include <dlgs.h>
#include <prsht.h>
#include <ocidl.h>

static BOOL hooked;
static int painted;

static BOOL names_office(HGLOBAL given, BOOL wide)
{
	const DEVNAMES *names = GlobalLock(given);
	if (!names)
		return FALSE;
	const BOOL right = wide ? !lstrcmpW((const WCHAR *)names + names->wDeviceOffset, L"Office") && !lstrcmpW((const WCHAR *)names + names->wDriverOffset, L"winspool")
		: !lstrcmpA((const char *)names + names->wDeviceOffset, "Office") && !lstrcmpA((const char *)names + names->wDriverOffset, "winspool");
	const BOOL first = names->wDefault == DN_DEFAULTPRN;
	GlobalUnlock(given);
	return right && first;
}

static int defaults(void)
{
	PRINTDLGW wide = {.lStructSize = sizeof wide, .Flags = PD_RETURNDEFAULT | PD_RETURNDC};
	PRINTDLGA narrow = {.lStructSize = sizeof narrow, .Flags = PD_RETURNDEFAULT | PD_RETURNIC};
	if (!PrintDlgW(&wide) || CommDlgExtendedError() || !wide.hDC || !names_office(wide.hDevNames, TRUE))
		return 1;
	const DEVMODEW *mode = GlobalLock(wide.hDevMode);
	if (!mode || lstrcmpW(mode->dmDeviceName, L"Office") || mode->dmPaperSize != DMPAPER_A4 || GetDeviceCaps(wide.hDC, LOGPIXELSX) != 300)
		return 2;
	GlobalUnlock(wide.hDevMode);
	DeleteDC(wide.hDC);
	if (!PrintDlgA(&narrow) || !narrow.hDC || !names_office(narrow.hDevNames, FALSE))
		return 3;
	const DEVMODEA *old = GlobalLock(narrow.hDevMode);
	if (!old || lstrcmpA((const char *)old->dmDeviceName, "Office") || old->dmSize != sizeof *old || old->dmPaperSize != DMPAPER_A4)
		return 4;
	GlobalUnlock(narrow.hDevMode);
	DeleteDC(narrow.hDC);
	if (PrintDlgW(&wide) || CommDlgExtendedError() != PDERR_RETDEFFAILURE)
		return 5;
	wide.Flags = PD_ENABLEPRINTHOOK;
	if (PrintDlgW(&wide) || CommDlgExtendedError() != CDERR_NOHOOK)
		return 6;
	wide.Flags = 0;
	wide.nMinPage = 9;
	if (PrintDlgW(&wide) || CommDlgExtendedError() != PDERR_INITFAILURE)
		return 7;
	wide.lStructSize = 4;
	return PrintDlgW(&wide) || CommDlgExtendedError() != CDERR_STRUCTSIZE ? 8 : 0;
}

static UINT_PTR CALLBACK print_hook(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	WCHAR name[32];
	if (message != WM_INITDIALOG)
		return 0;
	GetDlgItemTextW(dialog, cmb4, name, 32);
	hooked = ((PRINTDLGW *)lparam)->lCustData == 77 && !lstrcmpW(name, L"Office") && IsDlgButtonChecked(dialog, rad3) == BST_CHECKED &&
		GetDlgItemInt(dialog, edt1, NULL, FALSE) == 2 && GetDlgItemInt(dialog, edt2, NULL, FALSE) == 3 && !IsWindowEnabled(GetDlgItem(dialog, rad2)) &&
		!IsWindowEnabled(GetDlgItem(dialog, chx2));
	SetDlgItemInt(dialog, edt2, 5, FALSE);
	SetDlgItemInt(dialog, edt3, 4, FALSE);
	hooked = hooked && IsWindowEnabled(GetDlgItem(dialog, chx2));
	CheckDlgButton(dialog, chx2, BST_CHECKED);
	CheckDlgButton(dialog, chx1, BST_CHECKED);
	PostMessageW(dialog, WM_COMMAND, IDOK, 0);
	return 1;
}

static UINT_PTR CALLBACK setup_hook(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message != WM_INITDIALOG)
		return 0;
	const LRESULT papers = SendDlgItemMessageW(dialog, cmb2, CB_GETCOUNT, 0, 0);
	hooked = papers >= 5 && IsDlgButtonChecked(dialog, rad1) == BST_CHECKED;
	for (LRESULT index = 0; index < papers; ++index)
		if (SendDlgItemMessageW(dialog, cmb2, CB_GETITEMDATA, index, 0) == DMPAPER_A5)
			SendDlgItemMessageW(dialog, cmb2, CB_SETCURSEL, index, 0);
	CheckRadioButton(dialog, rad1, rad2, rad2);
	PostMessageW(dialog, WM_COMMAND, IDOK, 0);
	return 1;
}
