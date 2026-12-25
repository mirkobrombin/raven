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

static int job(void)
{
	PRINTDLGW request = {.lStructSize = sizeof request, .Flags = PD_PAGENUMS | PD_NOSELECTION | PD_ENABLEPRINTHOOK, .nFromPage = 2, .nToPage = 3, .nMinPage = 1,
		.nMaxPage = 9, .nCopies = 1, .lCustData = 77, .lpfnPrintHook = print_hook};
	if (!PrintDlgW(&request) || !hooked)
		return 10;
	if (request.nFromPage != 2 || request.nToPage != 5 || request.nCopies != 4)
		return 11;
	if ((request.Flags & (PD_PAGENUMS | PD_COLLATE | PD_PRINTTOFILE | PD_SELECTION)) != (PD_PAGENUMS | PD_COLLATE | PD_PRINTTOFILE))
		return 12;
	const DEVNAMES *names = GlobalLock(request.hDevNames);
	if (lstrcmpW((const WCHAR *)names + names->wOutputOffset, L"FILE:"))
		return 13;
	GlobalUnlock(request.hDevNames);
	/* With this flag the copies are in the settings alone. */
	request.Flags = PD_USEDEVMODECOPIESANDCOLLATE | PD_PAGENUMS | PD_NOSELECTION | PD_ENABLEPRINTHOOK;
	request.nToPage = 3;
	request.nCopies = 1;
	if (!PrintDlgW(&request) || request.nCopies != 1 || request.Flags & PD_COLLATE)
		return 14;
	const DEVMODEW *mode = GlobalLock(request.hDevMode);
	if (mode->dmCopies != 4 || mode->dmCollate != DMCOLLATE_TRUE)
		return 15;
	GlobalUnlock(request.hDevMode);
	request.Flags = PD_PRINTSETUP | PD_ENABLESETUPHOOK;
	request.lpfnSetupHook = setup_hook;
	hooked = FALSE;
	if (!PrintDlgW(&request) || !hooked)
		return 16;
	mode = GlobalLock(request.hDevMode);
	if (mode->dmOrientation != DMORIENT_LANDSCAPE || mode->dmPaperSize != DMPAPER_A5)
		return 17;
	GlobalUnlock(request.hDevMode);
	return 0;
}

/* ---- the property sheet ---- */

typedef struct Answers {
	const IPrintDialogCallbackVtbl *table;
	const IObjectWithSiteVtbl *site;
} Answers;

static const IID callback_iid = {0x5852a2c3, 0x6530, 0x11d1, {0xb6, 0xa3, 0x00, 0x00, 0xf8, 0x75, 0x7b, 0xf9}};
static const IID site_iid = {0xfc4801a3, 0x2ba9, 0x11cf, {0xa2, 0x29, 0x00, 0xaa, 0x00, 0x3d, 0x73, 0x52}};
static const IID services_iid = {0x509aaeda, 0x5639, 0x11d1, {0xb6, 0xa1, 0x00, 0x00, 0xf8, 0x75, 0x7b, 0xf9}};
static IPrintDialogServices *services;
static int begun, ended;
static HWND general;

static BOOL same(REFIID one, const IID *other)
{
	const DWORD *left = (const DWORD *)one, *right = (const DWORD *)other;
	return left[0] == right[0] && left[1] == right[1] && left[2] == right[2] && left[3] == right[3];
}

static HRESULT STDMETHODCALLTYPE answers_query(Answers *self, REFIID iid, void **out)
{
	*out = same(iid, &callback_iid) ? (void *)&self->table : same(iid, &site_iid) ? (void *)&self->site : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static HRESULT STDMETHODCALLTYPE no_query(void *self, REFIID iid, void **out) { return E_NOINTERFACE; }
static ULONG STDMETHODCALLTYPE counted(void *self) { return 1; }
static HRESULT STDMETHODCALLTYPE answers_change(Answers *self) { return S_OK; }

/* By now the page is filled and the services are there. */
static HRESULT STDMETHODCALLTYPE answers_done(Answers *self)
{
	WCHAR name[32], pages[32];
	UINT size = 32;
	GetDlgItemTextW(general, edt1, pages, 32);
	hooked = services && services->lpVtbl->GetCurrentPrinterName(services, (LPTSTR)name, &size) == S_OK && !lstrcmpW(name, L"Office") && !lstrcmpW(pages, L"2,4-6");
	SetDlgItemTextW(general, edt1, L"1,3-5,7");
	PostMessageW(GetAncestor(general, GA_ROOT), WM_COMMAND, IDOK, 0);
	return ++begun, S_OK;
}

static HRESULT STDMETHODCALLTYPE answers_message(Answers *self, HWND page, UINT message, WPARAM wparam, LPARAM lparam, LRESULT *result)
{
	if (message == WM_INITDIALOG)
		general = page;
	return S_FALSE;
}

static HRESULT STDMETHODCALLTYPE set_site(void *self, IUnknown *site)
{
	if (site)
		return IUnknown_QueryInterface(site, &services_iid, (void **)&services);
	++ended;
	return S_OK;
}
