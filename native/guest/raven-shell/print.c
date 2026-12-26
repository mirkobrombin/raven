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

void job_show(HWND window, Job *job)
{
	const DWORD flags = job->flags;
	fill_printers(GetDlgItem(window, PRINTERS), &job->device);
	show_device(window, job);
	CheckDlgButton(window, TO_FILE, (flags & PD_PRINTTOFILE) != 0);
	enable(window, TO_FILE, !(flags & PD_DISABLEPRINTTOFILE));
	if (flags & PD_HIDEPRINTTOFILE && GetDlgItem(window, TO_FILE))
		ShowWindow(GetDlgItem(window, TO_FILE), SW_HIDE);
	enable(window, SELECTION, !(flags & PD_NOSELECTION));
	enable(window, CURRENT_PAGE, !(flags & PD_NOCURRENTPAGE));
	static const int pages[] = {PAGES, FROM, TO, stc2, stc3};
	for (int index = 0; index < 5; ++index)
		enable(window, pages[index], !(flags & PD_NOPAGENUMS));
	if (!(flags & PD_NOPAGENUMS))
		show_pages(window, job);
	CheckRadioButton(window, ALL_PAGES, CURRENT_PAGE, flags & PD_PAGENUMS && !(flags & PD_NOPAGENUMS) ? PAGES :
		flags & PD_SELECTION && !(flags & PD_NOSELECTION) ? SELECTION : flags & PD_CURRENTPAGE && !(flags & PD_NOCURRENTPAGE) ? CURRENT_PAGE : ALL_PAGES);
	SetDlgItemInt(window, COPIES, job->copies ? job->copies : 1, FALSE);
	CheckDlgButton(window, COLLATE, (flags & PD_COLLATE) != 0);
	show_collated(window);
}

static BOOL wrong(HWND window, int id, const WCHAR *text)
{
	WCHAR title[64];
	GetWindowTextW(GetAncestor(window, GA_ROOT), title, ARRAYSIZE(title));
	MessageBoxW(window, text, title, MB_OK | MB_ICONEXCLAMATION);
	SetFocus(GetDlgItem(window, id));
	SendDlgItemMessageW(window, id, EM_SETSEL, 0, -1);
	return FALSE;
}

static BOOL out_of_pages(HWND window, const Job *job)
{
	WCHAR text[160];
	wsprintfW(text, L"This page number is not valid. Enter a number between %u and %u.", job->lowest, job->highest);
	return wrong(window, FROM, text);
}

static BOOL within(const Job *job, const PRINTPAGERANGE *range)
{
	return range->nFromPage >= job->lowest && range->nFromPage <= job->highest && range->nToPage >= job->lowest && range->nToPage <= job->highest;
}

/* A number out of the text; the largest there is for one that is too large. */
static BOOL read_number(const WCHAR **at, DWORD *value)
{
	const WCHAR *text = *at;
	ULONGLONG number = 0;
	while (*text == L' ')
		++text;
	if (*text < L'0' || *text > L'9')
		return FALSE;
	for (; *text >= L'0' && *text <= L'9'; ++text)
		if (number <= 0xffffffff)
			number = number * 10 + (*text - L'0');
	while (*text == L' ')
		++text;
	*value = number > 0xffffffff ? 0xffffffff : (DWORD)number;
	*at = text;
	return TRUE;
}

/* Pages and ranges of them with commas in between, as in 1,3,5-12. */
static BOOL take_ranges(HWND window, Job *job)
{
	WCHAR text[1024];
	const WCHAR *at = text;
	DWORD count = 0;
	GetDlgItemTextW(window, FROM, text, ARRAYSIZE(text));
	for (;; ++at) {
		PRINTPAGERANGE one;
		if (!read_number(&at, &one.nFromPage))
			break;
		one.nToPage = one.nFromPage;
		if (*at == L'-' && (++at, !read_number(&at, &one.nToPage)))
			break;
		if (!within(job, &one))
			return out_of_pages(window, job);
		if (count == job->room)
			return wrong(window, FROM, L"There are too many page ranges.");
		job->ranges[count++] = one;
		if (*at != L',' && *at != L';')
			break;
	}
	if (*at || !count)
		return wrong(window, FROM, L"Enter page numbers and/or page ranges separated by commas, such as 1,3,5-12.");
	job->count = count;
	return TRUE;
}

static BOOL take_pages(HWND window, Job *job)
{
	BOOL first, last;
	if (job->sheet)
		return take_ranges(window, job);
	PRINTPAGERANGE one = {GetDlgItemInt(window, FROM, &first, FALSE), GetDlgItemInt(window, TO, &last, FALSE)};
	if (!first)
		return wrong(window, FROM, L"The From value cannot be empty.");
	if (!last)
		one.nToPage = one.nFromPage;
	if (!within(job, &one))
		return out_of_pages(window, job);
	job->ranges[0] = one;
	return TRUE;
}

BOOL job_take(HWND window, Job *job)
{
	BOOL read;
	DWORD flags = job->flags & ~(DWORD)CHOSEN;
	const UINT copies = GetDlgItemInt(window, COPIES, &read, FALSE);
	if (GetDlgItem(window, COPIES) && (!read || !copies || copies > 9999))
		return wrong(window, COPIES, L"The number of copies must be between 1 and 9999.");
	if (IsDlgButtonChecked(window, PAGES) == BST_CHECKED) {
		if (!take_pages(window, job))
			return FALSE;
		flags |= PD_PAGENUMS;
	} else if (IsDlgButtonChecked(window, SELECTION) == BST_CHECKED) {
		flags |= PD_SELECTION;
	} else if (GetDlgItem(window, CURRENT_PAGE) && IsDlgButtonChecked(window, CURRENT_PAGE) == BST_CHECKED) {
		flags |= PD_CURRENTPAGE;
	}
	if (IsDlgButtonChecked(window, TO_FILE) == BST_CHECKED)
		flags |= PD_PRINTTOFILE;
	if (IsDlgButtonChecked(window, COLLATE) == BST_CHECKED)
		flags |= PD_COLLATE;
	if (GetDlgItem(window, COPIES))
		job->copies = copies;
	job->flags = flags;
	return TRUE;
}

BOOL job_command(HWND window, Job *job, WPARAM wparam, BOOL *changed)
{
	*changed = FALSE;
	switch (LOWORD(wparam)) {
	case PRINTERS:
		if (HIWORD(wparam) != CBN_SELCHANGE)
			return TRUE;
		if (take_printer(GetDlgItem(window, PRINTERS), &job->device))
			*changed = TRUE;
		else
			fill_printers(GetDlgItem(window, PRINTERS), &job->device);
		show_device(window, job);
		return TRUE;
	case PROPERTIES: {
		Setup setup = {.device = &job->device};
		show_setup(&setup, GetAncestor(window, GA_ROOT));
		return TRUE;
	}
	case FROM:
	case TO:
		/* Who types pages means to print those. */
		if (HIWORD(wparam) == EN_CHANGE && GetFocus() == GetDlgItem(window, LOWORD(wparam)))
			CheckRadioButton(window, ALL_PAGES, CURRENT_PAGE, PAGES);
		return TRUE;
	case COPIES:
		if (HIWORD(wparam) == EN_CHANGE)
			show_collated(window);
		return TRUE;
	}
	return FALSE;
}

void job_copies(Job *job)
{
	DEVMODEW *mode = job->device.mode;
	/* The copies of a printer that makes none itself are the program's work, whatever it asked for. */
	const BOOL in_settings = (job->flags & PD_USEDEVMODECOPIESANDCOLLATE) != 0 && device_asks(&job->device, DC_COPIES, NULL) > 1;
	mode->dmFields |= DM_COPIES;
	mode->dmCopies = (short)(in_settings ? job->copies : 1);
	if (!in_settings)
		return;
	mode->dmFields |= DM_COLLATE;
	mode->dmCollate = job->flags & PD_COLLATE ? DMCOLLATE_TRUE : DMCOLLATE_FALSE;
	job->copies = 1;
	job->flags &= ~(DWORD)PD_COLLATE;
}

/* ---- the plain dialog ---- */

typedef struct PrintDialog {
	Job job;
	Hook hook;
	PRINTDLGW *request;
} PrintDialog;

static INT_PTR CALLBACK print_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	PrintDialog *dialog = GetPropW(window, L"RavenPrintDialog");
	BOOL changed;
	if (message == WM_INITDIALOG) {
		dialog = (PrintDialog *)lparam;
		SetPropW(window, L"RavenPrintDialog", dialog);
		job_show(window, &dialog->job);
		if (GetDlgItem(window, pshHelp) && !(dialog->request->Flags & PD_SHOWHELP))
			ShowWindow(GetDlgItem(window, pshHelp), SW_HIDE);
		return dialog->hook ? (INT_PTR)dialog->hook(window, message, wparam, (LPARAM)dialog->request) : TRUE;
	}
	if (!dialog)
		return FALSE;
	if (dialog->hook) {
		const INT_PTR answer = (INT_PTR)dialog->hook(window, message, wparam, lparam);
		if (answer)
			return answer;
	}
	if (message == WM_DESTROY)
		RemovePropW(window, L"RavenPrintDialog");
	if (message != WM_COMMAND)
		return FALSE;
	switch (LOWORD(wparam)) {
	case IDOK:
		if (job_take(window, &dialog->job))
			EndDialog(window, IDOK);
		return TRUE;
	case IDCANCEL:
		EndDialog(window, IDCANCEL);
		return TRUE;
	case pshHelp:
		ask_help(window, dialog->request->hwndOwner, dialog->request);
		return TRUE;
	}
	return job_command(window, &dialog->job, wparam, &changed);
}

static void lay_out(Template *made)
{
	template_begin(made, L"Print", 288, 184);
	job_layout(made, FALSE);
	template_item(made, CLASS_BUTTON, L"&Help", pshHelp, BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP, 8, 164, 50, 14);
	template_item(made, CLASS_BUTTON, L"OK", IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP, 176, 164, 50, 14);
	template_item(made, CLASS_BUTTON, L"Cancel", IDCANCEL, BS_PUSHBUTTON | WS_TABSTOP, 230, 164, 50, 14);
}

/* The template a program brings, by its name or already loaded. FALSE when it asks for one that is not there. */
static BOOL own_template(const PRINTDLGW *request, DWORD by_name, DWORD loaded, const void *name, HGLOBAL held, BOOL wide, const DLGTEMPLATE **shown)
{
	if (request->Flags & (by_name | loaded))
		*shown = program_template(request->Flags & by_name ? request->hInstance : (HINSTANCE)held, name, (request->Flags & by_name) != 0, wide);
	return !(request->Flags & (by_name | loaded)) || *shown;
}

static INT_PTR ask_setup(PrintDialog *dialog, BOOL wide)
{
	PRINTDLGW *request = dialog->request;
	Setup setup = {.device = &dialog->job.device, .choose = TRUE, .help = (request->Flags & PD_SHOWHELP) != 0, .request = request, .owner = request->hwndOwner};
	if (request->Flags & PD_ENABLESETUPHOOK)
		setup.hook = (Hook)request->lpfnSetupHook;
	if (!own_template(request, PD_ENABLESETUPTEMPLATE, PD_ENABLESETUPTEMPLATEHANDLE, request->lpSetupTemplateName, request->hSetupTemplate, wide, &setup.shown))
		return IDCANCEL;
	const INT_PTR answer = show_setup(&setup, request->hwndOwner);
	if (answer == -1)
		dialog_failure(CDERR_DIALOGFAILURE);
	return answer;
}

static INT_PTR ask_job(PrintDialog *dialog, BOOL wide)
{
	PRINTDLGW *request = dialog->request;
	Template made;
	const DLGTEMPLATE *shown = (const DLGTEMPLATE *)made.words;
	if (request->Flags & PD_ENABLEPRINTHOOK)
		dialog->hook = (Hook)request->lpfnPrintHook;
	if (!own_template(request, PD_ENABLEPRINTTEMPLATE, PD_ENABLEPRINTTEMPLATEHANDLE, request->lpPrintTemplateName, request->hPrintTemplate, wide, &shown))
		return IDCANCEL;
	if (shown == (const DLGTEMPLATE *)made.words)
		lay_out(&made);
	const INT_PTR answer = DialogBoxIndirectParamW(GetModuleHandleW(NULL), shown, request->hwndOwner, print_proc, (LPARAM)dialog);
	if (answer == -1)
		dialog_failure(CDERR_DIALOGFAILURE);
	return answer;
}

static BOOL give_job(PrintDialog *dialog, BOOL wide)
{
	PRINTDLGW *request = dialog->request;
	Job *job = &dialog->job;
	const DWORD flags = request->Flags;
	if (!(flags & (PD_PRINTSETUP | PD_RETURNDEFAULT))) {
		job_copies(job);
		request->nFromPage = (WORD)job->ranges[0].nFromPage;
		request->nToPage = (WORD)job->ranges[0].nToPage;
		request->nCopies = (WORD)job->copies;
		request->Flags = job->flags;
	}
	if (flags & PD_RETURNDEFAULT)
		request->nCopies = 1;
	if (!device_give(&job->device, &request->hDevMode, &request->hDevNames, wide, (request->Flags & PD_PRINTTOFILE) != 0))
		return FALSE;
	if (flags & (PD_RETURNDC | PD_RETURNIC) && !(request->hDC = device_context(&job->device, !(flags & PD_RETURNDC))))
		return dialog_failure(PDERR_CREATEICFAILURE);
	return TRUE;
}

/* Both forms hold the same fields; what differs is the text in the handles and the names of the templates. */
static BOOL print_dialog(PRINTDLGW *request, BOOL wide)
{
	PRINTPAGERANGE pages;
	if (!request || request->lStructSize != sizeof *request)
		return dialog_failure(CDERR_STRUCTSIZE);
	const DWORD flags = request->Flags;
	if ((flags & PD_ENABLEPRINTHOOK && !request->lpfnPrintHook) || (flags & PD_ENABLESETUPHOOK && !request->lpfnSetupHook))
		return dialog_failure(CDERR_NOHOOK);
	if (flags & PD_RETURNDEFAULT && (request->hDevMode || request->hDevNames))
		return dialog_failure(PDERR_RETDEFFAILURE);
	if (!(flags & (PD_RETURNDEFAULT | PD_PRINTSETUP | PD_NOPAGENUMS)) && request->nMaxPage < request->nMinPage)
		return dialog_failure(PDERR_INITFAILURE);
	PrintDialog dialog = {.request = request};
	set_dialog_error(0);
	pages = (PRINTPAGERANGE){request->nFromPage, request->nToPage};
	dialog.job = (Job){.flags = flags, .lowest = request->nMinPage, .highest = request->nMaxPage, .copies = request->nCopies, .ranges = &pages, .count = 1, .room = 1};
	if (!device_open(&dialog.job.device, request->hDevMode, request->hDevNames, wide))
		return FALSE;
	const DEVMODEW *mode = dialog.job.device.mode;
	if (flags & PD_USEDEVMODECOPIESANDCOLLATE) {
		dialog.job.copies = mode->dmFields & DM_COPIES ? (DWORD)mode->dmCopies : 1;
		dialog.job.flags &= ~(DWORD)PD_COLLATE;
		if (request->hDevMode && mode->dmFields & DM_COLLATE && mode->dmCollate == DMCOLLATE_TRUE)
			dialog.job.flags |= PD_COLLATE;
	}
	const INT_PTR answer = flags & PD_RETURNDEFAULT ? IDOK : flags & PD_PRINTSETUP ? ask_setup(&dialog, wide) : ask_job(&dialog, wide);
	const BOOL done = answer == IDOK && give_job(&dialog, wide);
	device_close(&dialog.job.device);
	return done;
}

BOOL WINAPI PrintDlgW(LPPRINTDLGW request) { return print_dialog(request, TRUE); }
BOOL WINAPI PrintDlgA(LPPRINTDLGA request) { return print_dialog((PRINTDLGW *)request, FALSE); }
