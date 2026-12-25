/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: PrintDlg. The control numbers are those of the system's template, which hooks and templates of programs go by. */
#include "print.h"

enum { PRINTERS = cmb4, PROPERTIES = psh2, TO_FILE = chx1, COLLATE = chx2, ALL_PAGES = rad1, SELECTION = rad2, PAGES = rad3, FROM = edt1, TO = edt2, COPIES = edt3 };
enum { CHOSEN = PD_PAGENUMS | PD_SELECTION | PD_CURRENTPAGE | PD_PRINTTOFILE | PD_COLLATE };

/* ---- the controls of both forms ---- */

void job_layout(Template *made, BOOL sheet)
{
	const DWORD radio = BS_AUTORADIOBUTTON, plain = SS_LEFTNOWORDWRAP | SS_NOPREFIX;
	template_item(made, CLASS_BUTTON, L"Printer", grp4, BS_GROUPBOX | WS_GROUP, 8, 4, 272, 84);
	template_item(made, CLASS_STATIC, L"&Name:", stc6, SS_LEFT, 16, 20, 36, 8);
	template_item(made, CLASS_COMBOBOX, L"", PRINTERS, CBS_DROPDOWNLIST | CBS_HASSTRINGS | CBS_SORT | WS_VSCROLL | WS_TABSTOP | WS_GROUP, 52, 18, 152, 120);
	template_item(made, CLASS_BUTTON, L"&Properties", PROPERTIES, BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP, 212, 17, 60, 14);
	template_item(made, CLASS_STATIC, L"Status:", stc8, SS_LEFT, 16, 36, 36, 10);
	template_item(made, CLASS_STATIC, L"", stc12, plain, 52, 36, 220, 10);
	template_item(made, CLASS_STATIC, L"Type:", stc7, SS_LEFT, 16, 48, 36, 10);
	template_item(made, CLASS_STATIC, L"", stc11, plain, 52, 48, 220, 10);
	template_item(made, CLASS_STATIC, L"Where:", stc10, SS_LEFT, 16, 60, 36, 10);
	template_item(made, CLASS_STATIC, L"", stc14, plain, 52, 60, 220, 10);
	template_item(made, CLASS_STATIC, L"Comment:", stc9, SS_LEFT, 16, 72, 36, 10);
	template_item(made, CLASS_STATIC, L"", stc13, plain, 52, 72, 144, 10);
	template_item(made, CLASS_BUTTON, L"Print to fi&le", TO_FILE, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, 212, 71, 62, 12);
	template_item(made, CLASS_BUTTON, L"Print range", grp1, BS_GROUPBOX | WS_GROUP, 8, 92, 144, 64);
	template_item(made, CLASS_BUTTON, L"&All", ALL_PAGES, radio | WS_TABSTOP | WS_GROUP, 16, 104, 64, 12);
	template_item(made, CLASS_BUTTON, L"&Selection", SELECTION, radio, 16, sheet ? 118 : 136, 64, 12);
	if (sheet)
		template_item(made, CLASS_BUTTON, L"C&urrent page", CURRENT_PAGE, radio, 84, 118, 64, 12);
	template_item(made, CLASS_BUTTON, L"Pa&ges:", PAGES, radio, 16, sheet ? 134 : 120, 36, 12);
	if (sheet) {
		template_item(made, CLASS_EDIT, L"", FROM, ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP | WS_GROUP, 56, 134, 88, 12);
	} else {
		template_item(made, CLASS_STATIC, L"&from:", stc2, SS_RIGHT, 52, 122, 20, 8);
		template_item(made, CLASS_EDIT, L"", FROM, ES_NUMBER | WS_BORDER | WS_TABSTOP | WS_GROUP, 74, 120, 26, 12);
		template_item(made, CLASS_STATIC, L"&to:", stc3, SS_RIGHT, 100, 122, 16, 8);
		template_item(made, CLASS_EDIT, L"", TO, ES_NUMBER | WS_BORDER | WS_TABSTOP | WS_GROUP, 118, 120, 26, 12);
	}
	template_item(made, CLASS_BUTTON, L"Copies", grp2, BS_GROUPBOX | WS_GROUP, 160, 92, 120, 64);
	template_item(made, CLASS_STATIC, L"Number of &copies:", stc5, SS_LEFT, 168, 108, 68, 8);
	template_item(made, CLASS_EDIT, L"", COPIES, ES_NUMBER | WS_BORDER | WS_TABSTOP | WS_GROUP, 240, 106, 32, 12);
	template_item(made, CLASS_BUTTON, L"C&ollate", COLLATE, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, 168, 130, 60, 12);
}

static void show_device(HWND window, const Job *job)
{
	WCHAR standard[MAX_PATH];
	DWORD room = ARRAYSIZE(standard);
	const BOOL first = spooler()->default_printer(standard, &room) && !lstrcmpiW(standard, job->device.printer);
	SetDlgItemTextW(window, stc12, first ? L"Default printer; Ready" : L"Ready");
	SetDlgItemTextW(window, stc11, job->device.driver);
	SetDlgItemTextW(window, stc14, job->device.port);
	SetDlgItemTextW(window, stc13, job->device.comment);
}

static void show_pages(HWND window, const Job *job)
{
	WCHAR text[512];
	int length = 0;
	*text = 0;
	if (!job->sheet) {
		/* 0xffff leaves a field empty. */
		if (job->ranges[0].nFromPage != 0xffff)
			SetDlgItemInt(window, FROM, job->ranges[0].nFromPage, FALSE);
		if (job->ranges[0].nToPage != 0xffff)
			SetDlgItemInt(window, TO, job->ranges[0].nToPage, FALSE);
		return;
	}
	for (DWORD index = 0; index < job->count && length < 480; ++index) {
		const PRINTPAGERANGE *one = &job->ranges[index];
		length += wsprintfW(text + length, one->nFromPage == one->nToPage ? L"%s%u" : L"%s%u-%u", index ? L"," : L"", one->nFromPage, one->nToPage);
	}
	SetDlgItemTextW(window, FROM, text);
}

static void show_collated(HWND window)
{
	BOOL read;
	const UINT copies = GetDlgItemInt(window, COPIES, &read, FALSE);
	if (GetDlgItem(window, COLLATE))
		EnableWindow(GetDlgItem(window, COLLATE), read && copies > 1);
}

static void enable(HWND window, int id, BOOL enabled)
{
	if (GetDlgItem(window, id))
		EnableWindow(GetDlgItem(window, id), enabled);
}
