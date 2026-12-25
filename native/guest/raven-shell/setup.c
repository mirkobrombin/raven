/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the dialog of a printer's paper, tray and orientation. It is the "Print Setup" of older programs, which choose the
 * printer in it too, and what the Properties button of the print dialog opens. The control numbers are those of the system's template. */
#include "printing.h"

enum { BOTH_SIDES = chx1, IN_COLOR = chx3, PRINTERS = cmb1, PAPERS = cmb2, TRAYS = cmb3, PORTRAIT = rad1, LANDSCAPE = rad2 };

static Setup *setup_of(HWND window) { return GetPropW(window, L"RavenPrintSetup"); }

static void show_device(HWND window, const Setup *setup)
{
	const DEVMODEW *mode = setup->device->mode;
	SetDlgItemTextW(window, stc11, setup->device->driver);
	SetDlgItemTextW(window, stc14, setup->device->port);
	SetDlgItemTextW(window, stc13, setup->device->comment);
	fill_papers(GetDlgItem(window, PAPERS), setup->device);
	fill_trays(GetDlgItem(window, TRAYS), setup->device);
	CheckRadioButton(window, PORTRAIT, LANDSCAPE, mode->dmFields & DM_ORIENTATION && mode->dmOrientation == DMORIENT_LANDSCAPE ? LANDSCAPE : PORTRAIT);
	EnableWindow(GetDlgItem(window, BOTH_SIDES), device_asks(setup->device, DC_DUPLEX, NULL) > 0);
	CheckDlgButton(window, BOTH_SIDES, mode->dmFields & DM_DUPLEX && mode->dmDuplex > DMDUP_SIMPLEX);
	EnableWindow(GetDlgItem(window, IN_COLOR), device_asks(setup->device, DC_COLORDEVICE, NULL) > 0);
	CheckDlgButton(window, IN_COLOR, !(mode->dmFields & DM_COLOR) || mode->dmColor == DMCOLOR_COLOR);
}

static void take_settings(HWND window, Setup *setup)
{
	DEVMODEW *mode = setup->device->mode;
	take_paper(GetDlgItem(window, PAPERS), setup->device);
	take_tray(GetDlgItem(window, TRAYS), setup->device);
	set_landscape(setup->device, IsDlgButtonChecked(window, LANDSCAPE) == BST_CHECKED);
	if (GetDlgItem(window, BOTH_SIDES) && IsWindowEnabled(GetDlgItem(window, BOTH_SIDES))) {
		const BOOL both = IsDlgButtonChecked(window, BOTH_SIDES) == BST_CHECKED;
		/* Which edge the pages turn over was chosen elsewhere, if at all. */
		if (!both)
			mode->dmDuplex = DMDUP_SIMPLEX;
		else if (mode->dmDuplex <= DMDUP_SIMPLEX)
			mode->dmDuplex = DMDUP_VERTICAL;
		mode->dmFields |= DM_DUPLEX;
	}
	if (GetDlgItem(window, IN_COLOR) && IsWindowEnabled(GetDlgItem(window, IN_COLOR))) {
		mode->dmColor = IsDlgButtonChecked(window, IN_COLOR) == BST_CHECKED ? DMCOLOR_COLOR : DMCOLOR_MONOCHROME;
		mode->dmFields |= DM_COLOR;
	}
}

static INT_PTR CALLBACK setup_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	Setup *setup = setup_of(window);
	if (message == WM_INITDIALOG) {
		setup = (Setup *)lparam;
		SetPropW(window, L"RavenPrintSetup", setup);
		fill_printers(GetDlgItem(window, PRINTERS), setup->device);
		EnableWindow(GetDlgItem(window, PRINTERS), setup->choose);
		if (GetDlgItem(window, pshHelp) && !setup->help)
			ShowWindow(GetDlgItem(window, pshHelp), SW_HIDE);
		show_device(window, setup);
		return setup->hook ? (INT_PTR)setup->hook(window, message, wparam, (LPARAM)setup->request) : TRUE;
	}
	if (!setup)
		return FALSE;
	if (setup->hook) {
		const INT_PTR answer = (INT_PTR)setup->hook(window, message, wparam, lparam);
		if (answer)
			return answer;
	}
	if (message == WM_DESTROY)
		RemovePropW(window, L"RavenPrintSetup");
	if (message != WM_COMMAND)
		return FALSE;
	switch (LOWORD(wparam)) {
	case IDOK:
		take_settings(window, setup);
		EndDialog(window, IDOK);
		return TRUE;
	case IDCANCEL:
		EndDialog(window, IDCANCEL);
		return TRUE;
	case pshHelp:
		ask_help(window, setup->owner, setup->request);
		return TRUE;
	case PRINTERS:
		if (HIWORD(wparam) == CBN_SELCHANGE) {
			take_settings(window, setup);
			if (!take_printer(GetDlgItem(window, PRINTERS), setup->device))
				fill_printers(GetDlgItem(window, PRINTERS), setup->device);
			show_device(window, setup);
		}
		return TRUE;
	}
	return FALSE;
}
