/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: PageSetupDlg, which asks for the paper, its orientation and the margins, and draws a page that shows them. A program may
 * draw parts of that page itself. The control numbers are those of the system's template. */
#include "printing.h"

enum { PAPERS = cmb2, TRAYS = cmb3, PORTRAIT = rad1, LANDSCAPE = rad2, LEFT_EDGE = edt4, TOP_EDGE = edt5, RIGHT_EDGE = edt6, BOTTOM_EDGE = edt7,
	OTHER_PRINTER = psh3, SAMPLE = rct1 };

typedef struct PageDialog {
	Device device;
	PAGESETUPDLGW *request;
	Hook hook, paint;
	/* In hundredths of a millimeter or thousandths of an inch. */
	BOOL metric;
	RECT margin, least;
	SIZE paper;
} PageDialog;

static const int edges[] = {LEFT_EDGE, TOP_EDGE, RIGHT_EDGE, BOTTOM_EDGE};

static LONG *edge_of(RECT *margins, int index) { return (LONG *)margins + index; }

/* ---- measures ---- */

static BOOL metric_locale(void)
{
	DWORD measure = 0;
	GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_IMEASURE | LOCALE_RETURN_NUMBER, (WCHAR *)&measure, sizeof measure / sizeof(WCHAR));
	return !measure;
}

static void measure_paper(PageDialog *dialog)
{
	const SIZE tenths = device_paper(&dialog->device);
	dialog->paper = dialog->metric ? (SIZE){tenths.cx * 10, tenths.cy * 10} : (SIZE){MulDiv(tenths.cx, 1000, 254), MulDiv(tenths.cy, 1000, 254)};
}

/* What the printer leaves free around a page. */
static void measure_least(PageDialog *dialog)
{
	const HDC paper = device_context(&dialog->device, TRUE);
	const int unit = dialog->metric ? 2540 : 1000;
	if (!paper)
		return;
	const int across = GetDeviceCaps(paper, LOGPIXELSX), down = GetDeviceCaps(paper, LOGPIXELSY), left = GetDeviceCaps(paper, PHYSICALOFFSETX),
		top = GetDeviceCaps(paper, PHYSICALOFFSETY);
	const int right = GetDeviceCaps(paper, PHYSICALWIDTH) - left - GetDeviceCaps(paper, HORZRES),
		bottom = GetDeviceCaps(paper, PHYSICALHEIGHT) - top - GetDeviceCaps(paper, VERTRES);
	DeleteDC(paper);
	if (across > 0 && down > 0)
		dialog->least = (RECT){MulDiv(left, unit, across), MulDiv(top, unit, down), MulDiv(max(right, 0), unit, across), MulDiv(max(bottom, 0), unit, down)};
}

static WCHAR decimal_point(void)
{
	WCHAR text[4] = L".";
	GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, text, ARRAYSIZE(text));
	return *text;
}

/* Millimeters, or inches, with as many decimals as there are. */
static void show_measure(HWND window, int id, LONG value, BOOL metric)
{
	const LONG whole = metric ? 100 : 1000;
	WCHAR text[32];
	int length = wsprintfW(text, metric ? L"%d%c%02d" : L"%d%c%03d", value / whole, decimal_point(), value % whole);
	while (text[length - 1] == L'0')
		text[--length] = 0;
	if (text[length - 1] < L'0' || text[length - 1] > L'9')
		text[--length] = 0;
	SetDlgItemTextW(window, id, text);
}

static BOOL read_measure(HWND window, int id, BOOL metric, LONG *value)
{
	const WCHAR point = decimal_point();
	WCHAR text[32];
	const WCHAR *at = text;
	LONG whole = 0, part = 0, place = metric ? 100 : 1000;
	GetDlgItemTextW(window, id, text, ARRAYSIZE(text));
	while (*at == L' ')
		++at;
	if (!*at)
		return FALSE;
	for (; *at >= L'0' && *at <= L'9'; ++at)
		if ((whole = whole * 10 + (*at - L'0')) > 10000)
			return FALSE;
	const LONG unit = place;
	if (*at == point || *at == L'.' || *at == L',')
		for (++at; *at >= L'0' && *at <= L'9'; ++at)
			part += (*at - L'0') * (place /= 10);
	/* The name of the unit may follow. */
	while (*at == L' ')
		++at;
	if (*at && *at != L'"' && *at != L'i' && *at != L'm')
		return FALSE;
	*value = whole * unit + part;
	return TRUE;
}

/* ---- the page that shows the choice ---- */

static BOOL draws(PageDialog *dialog, HWND window, UINT message, HDC dc, const RECT *area)
{
	RECT copy = *area;
	return dialog->paint && dialog->paint(window, message, (WPARAM)dc, (LPARAM)&copy);
}

static void draw_text_lines(HDC dc, const RECT *area)
{
	const int step = max(3, (area->bottom - area->top) / 16);
	const HPEN pen = CreatePen(PS_SOLID, 1, RGB(128, 128, 128)), before = SelectObject(dc, pen);
	int line = 0;
	for (int y = area->top + 2; y < area->bottom - 1; y += step, ++line) {
		/* Every fifth line ends a paragraph. */
		const int right = line % 5 == 4 ? area->left + (area->right - area->left) * 3 / 5 : area->right - 1;
		MoveToEx(dc, area->left + 1, y, NULL);
		LineTo(dc, right, y);
	}
	SelectObject(dc, before);
	DeleteObject(pen);
}

/* The page in the middle of its place, as large as fits, and its parts in the order programs expect to be asked about them. */
static void draw_page(PageDialog *dialog, HWND window, HDC dc, const RECT *place)
{
	enum { LANDSCAPE_PAGE = 0x0001, PORTRAIT_PAGE = 0x0005 };
	const DEVMODEW *mode = dialog->device.mode;
	const BOOL landscape = mode->dmFields & DM_ORIENTATION && mode->dmOrientation == DMORIENT_LANDSCAPE;
	const LONG across = max(dialog->paper.cx, 1), down = max(dialog->paper.cy, 1);
	SIZE size = {place->right - place->left - 6, place->bottom - place->top - 6};
	if (MulDiv(size.cx, down, across) <= size.cy)
		size.cy = MulDiv(size.cx, down, across);
	else
		size.cx = MulDiv(size.cy, across, down);
	RECT page = {(place->left + place->right - size.cx) / 2, (place->top + place->bottom - size.cy) / 2, 0, 0};
	page.right = page.left + size.cx;
	page.bottom = page.top + size.cy;
	FillRect(dc, place, GetSysColorBrush(COLOR_BTNFACE));
	RECT shadow = {page.left + 3, page.top + 3, page.right + 3, page.bottom + 3};
	FillRect(dc, &shadow, GetSysColorBrush(COLOR_BTNSHADOW));
	FillRect(dc, &page, GetStockObject(WHITE_BRUSH));
	FrameRect(dc, &page, GetStockObject(BLACK_BRUSH));
	if (dialog->request->Flags & PSD_DISABLEPAGEPAINTING)
		return;
	const RECT *insides[] = {&dialog->least, &dialog->margin};
	RECT inner[2];
	for (int index = 0; index < 2; ++index)
		inner[index] = (RECT){page.left + MulDiv(insides[index]->left, size.cx, across), page.top + MulDiv(insides[index]->top, size.cy, down),
			page.right - MulDiv(insides[index]->right, size.cx, across), page.bottom - MulDiv(insides[index]->bottom, size.cy, down)};
	if (dialog->paint && dialog->paint(window, WM_PSD_PAGESETUPDLG, MAKELONG(mode->dmPaperSize, landscape ? LANDSCAPE_PAGE : PORTRAIT_PAGE), (LPARAM)dialog->request))
		return;
	if (draws(dialog, window, WM_PSD_FULLPAGERECT, dc, &page) || draws(dialog, window, WM_PSD_MINMARGINRECT, dc, &inner[0]))
		return;
	if (!draws(dialog, window, WM_PSD_MARGINRECT, dc, &inner[1]) && inner[1].right > inner[1].left && inner[1].bottom > inner[1].top)
		DrawFocusRect(dc, &inner[1]);
	InflateRect(&inner[1], -1, -1);
	if (!draws(dialog, window, WM_PSD_GREEKTEXTRECT, dc, &inner[1]))
		draw_text_lines(dc, &inner[1]);
	draws(dialog, window, WM_PSD_YAFULLPAGERECT, dc, &page);
}

static LRESULT CALLBACK sample_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	PageDialog *dialog = GetPropW(GetParent(window), L"RavenPageSetup");
	PAINTSTRUCT paint;
	RECT area;
	if (dialog && message == WM_PAINT) {
		const HDC dc = BeginPaint(window, &paint);
		GetClientRect(window, &area);
		draw_page(dialog, window, dc, &area);
		EndPaint(window, &paint);
		return 0;
	}
	return message == WM_ERASEBKGND ? 1 : DefWindowProcW(window, message, wparam, lparam);
}

/* ---- the dialog ---- */

static void show_sample(HWND window)
{
	if (GetDlgItem(window, SAMPLE))
		InvalidateRect(GetDlgItem(window, SAMPLE), NULL, FALSE);
}

static void show_device(HWND window, PageDialog *dialog)
{
	const DEVMODEW *mode = dialog->device.mode;
	fill_papers(GetDlgItem(window, PAPERS), &dialog->device);
	fill_trays(GetDlgItem(window, TRAYS), &dialog->device);
	CheckRadioButton(window, PORTRAIT, LANDSCAPE, mode->dmFields & DM_ORIENTATION && mode->dmOrientation == DMORIENT_LANDSCAPE ? LANDSCAPE : PORTRAIT);
	measure_paper(dialog);
	show_sample(window);
}

static void start(HWND window, PageDialog *dialog)
{
	static const struct { DWORD flag; int ids[6]; } disabled[] = {
		{PSD_DISABLEMARGINS, {LEFT_EDGE, TOP_EDGE, RIGHT_EDGE, BOTTOM_EDGE}}, {PSD_DISABLEORIENTATION, {PORTRAIT, LANDSCAPE}},
		{PSD_DISABLEPAPER, {PAPERS, TRAYS, stc2, stc3}}, {PSD_DISABLEPRINTER, {OTHER_PRINTER}}};
	SetPropW(window, L"RavenPageSetup", dialog);
	if (GetDlgItem(window, SAMPLE))
		SetWindowLongPtrW(GetDlgItem(window, SAMPLE), GWLP_WNDPROC, (LONG_PTR)sample_proc);
	if (GetDlgItem(window, grp4))
		SetDlgItemTextW(window, grp4, dialog->metric ? L"Margins (millimeters)" : L"Margins (inches)");
	for (int index = 0; index < 4; ++index)
		show_measure(window, edges[index], *edge_of(&dialog->margin, index), dialog->metric);
	for (int row = 0; row < ARRAYSIZE(disabled); ++row)
		for (int index = 0; dialog->request->Flags & disabled[row].flag && index < 6 && disabled[row].ids[index]; ++index)
			if (GetDlgItem(window, disabled[row].ids[index]))
				EnableWindow(GetDlgItem(window, disabled[row].ids[index]), FALSE);
	if (GetDlgItem(window, pshHelp) && !(dialog->request->Flags & PSD_SHOWHELP))
		ShowWindow(GetDlgItem(window, pshHelp), SW_HIDE);
	show_device(window, dialog);
}

static BOOL wrong(HWND window, int id)
{
	WCHAR title[64];
	GetWindowTextW(window, title, ARRAYSIZE(title));
	MessageBoxW(window, L"The margins do not fit the size of the page. Enter different margins.", title, MB_OK | MB_ICONEXCLAMATION);
	SetFocus(GetDlgItem(window, id));
	SendDlgItemMessageW(window, id, EM_SETSEL, 0, -1);
	return FALSE;
}

static BOOL take_margins(HWND window, PageDialog *dialog)
{
	for (int index = 0; index < 4; ++index)
		if (GetDlgItem(window, edges[index]) && (!read_measure(window, edges[index], dialog->metric, edge_of(&dialog->margin, index)) ||
			*edge_of(&dialog->margin, index) < *edge_of(&dialog->least, index)))
			return wrong(window, edges[index]);
	if (dialog->margin.left + dialog->margin.right >= dialog->paper.cx)
		return wrong(window, LEFT_EDGE);
	return dialog->margin.top + dialog->margin.bottom < dialog->paper.cy || wrong(window, TOP_EDGE);
}

/* The margins turn with the page, so that what is left of the text stays there. */
static void turn(HWND window, PageDialog *dialog, BOOL landscape)
{
	const DEVMODEW *mode = dialog->device.mode;
	const BOOL before = mode->dmFields & DM_ORIENTATION && mode->dmOrientation == DMORIENT_LANDSCAPE;
	if (before == landscape)
		return;
	set_landscape(&dialog->device, landscape);
	RECT *const both[] = {&dialog->margin, &dialog->least};
	for (int index = 0; index < 2; ++index) {
		const RECT old = *both[index];
		*both[index] = landscape ? (RECT){old.bottom, old.left, old.top, old.right} : (RECT){old.top, old.right, old.bottom, old.left};
	}
	for (int index = 0; index < 4; ++index)
		show_measure(window, edges[index], *edge_of(&dialog->margin, index), dialog->metric);
	measure_paper(dialog);
	show_sample(window);
}

static BOOL command(HWND window, PageDialog *dialog, int id, int code)
{
	switch (id) {
	case IDOK:
		take_tray(GetDlgItem(window, TRAYS), &dialog->device);
		if (take_margins(window, dialog))
			EndDialog(window, IDOK);
		return TRUE;
	case IDCANCEL:
		EndDialog(window, IDCANCEL);
		return TRUE;
	case pshHelp:
		ask_help(window, dialog->request->hwndOwner, dialog->request);
		return TRUE;
	case PORTRAIT:
	case LANDSCAPE:
		turn(window, dialog, id == LANDSCAPE);
		return TRUE;
	case PAPERS:
		if (code == CBN_SELCHANGE) {
			take_paper(GetDlgItem(window, PAPERS), &dialog->device);
			measure_paper(dialog);
			show_sample(window);
		}
		return TRUE;
	case OTHER_PRINTER: {
		Setup setup = {.device = &dialog->device, .choose = TRUE};
		take_tray(GetDlgItem(window, TRAYS), &dialog->device);
		if (show_setup(&setup, window) == IDOK)
			show_device(window, dialog);
		return TRUE;
	}
	}
	for (int index = 0; index < 4; ++index)
		if (id == edges[index] && code == EN_CHANGE && read_measure(window, id, dialog->metric, edge_of(&dialog->margin, index)))
			show_sample(window);
	return FALSE;
}

static INT_PTR CALLBACK page_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	PageDialog *dialog = GetPropW(window, L"RavenPageSetup");
	if (message == WM_INITDIALOG) {
		dialog = (PageDialog *)lparam;
		start(window, dialog);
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
		RemovePropW(window, L"RavenPageSetup");
	return message == WM_COMMAND && command(window, dialog, LOWORD(wparam), HIWORD(wparam));
}

static void lay_out(Template *made)
{
	const DWORD list = CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP | WS_GROUP, field = ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP | WS_GROUP;
	static const struct { const WCHAR *label; WORD text; short x, y; } margins[] = {
		{L"&Left:", stc15, 88, 172}, {L"&Top:", stc17, 88, 190}, {L"&Right:", stc16, 160, 172}, {L"&Bottom:", stc18, 160, 190}};
	template_begin(made, L"Page Setup", 240, 234);
	template_item(made, CLASS_STATIC, L"", SAMPLE, SS_LEFT, 80, 6, 80, 80);
	template_item(made, CLASS_BUTTON, L"Paper", grp2, BS_GROUPBOX | WS_GROUP, 8, 90, 224, 56);
	template_item(made, CLASS_STATIC, L"Si&ze:", stc2, SS_LEFT, 16, 106, 36, 8);
	template_item(made, CLASS_COMBOBOX, L"", PAPERS, list, 64, 104, 160, 160);
	template_item(made, CLASS_STATIC, L"&Source:", stc3, SS_LEFT, 16, 126, 36, 8);
	template_item(made, CLASS_COMBOBOX, L"", TRAYS, list, 64, 124, 160, 160);
	template_item(made, CLASS_BUTTON, L"Orientation", grp1, BS_GROUPBOX | WS_GROUP, 8, 156, 64, 56);
	template_item(made, CLASS_BUTTON, L"P&ortrait", PORTRAIT, BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP, 16, 170, 52, 12);
	template_item(made, CLASS_BUTTON, L"L&andscape", LANDSCAPE, BS_AUTORADIOBUTTON, 16, 190, 52, 12);
	template_item(made, CLASS_BUTTON, L"Margins", grp4, BS_GROUPBOX | WS_GROUP, 80, 156, 152, 56);
	for (int index = 0; index < 4; ++index) {
		template_item(made, CLASS_STATIC, margins[index].label, margins[index].text, SS_LEFT, margins[index].x, margins[index].y + 2, 30, 8);
		template_item(made, CLASS_EDIT, L"", (WORD)edges[index], field, margins[index].x + 32, margins[index].y, 28, 12);
	}
	template_item(made, CLASS_BUTTON, L"&Help", pshHelp, BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP, 8, 216, 50, 14);
	template_item(made, CLASS_BUTTON, L"OK", IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP, 66, 216, 50, 14);
	template_item(made, CLASS_BUTTON, L"Cancel", IDCANCEL, BS_PUSHBUTTON | WS_TABSTOP, 120, 216, 50, 14);
	template_item(made, CLASS_BUTTON, L"&Printer...", OTHER_PRINTER, BS_PUSHBUTTON | WS_TABSTOP, 182, 216, 50, 14);
}

static BOOL ask(PageDialog *dialog, BOOL wide)
{
	const PAGESETUPDLGW *request = dialog->request;
	Template made;
	const DLGTEMPLATE *shown = (const DLGTEMPLATE *)made.words;
	if (request->Flags & (PSD_ENABLEPAGESETUPTEMPLATE | PSD_ENABLEPAGESETUPTEMPLATEHANDLE)) {
		const BOOL by_name = (request->Flags & PSD_ENABLEPAGESETUPTEMPLATE) != 0;
		if (!(shown = program_template(by_name ? request->hInstance : (HINSTANCE)request->hPageSetupTemplate, request->lpPageSetupTemplateName, by_name, wide)))
			return FALSE;
	} else {
		lay_out(&made);
	}
	const INT_PTR answer = DialogBoxIndirectParamW(GetModuleHandleW(NULL), shown, request->hwndOwner, page_proc, (LPARAM)dialog);
	return answer == -1 ? dialog_failure(CDERR_DIALOGFAILURE) : answer == IDOK;
}

static BOOL page_setup(PAGESETUPDLGW *request, BOOL wide)
{
	if (!request || request->lStructSize != sizeof *request)
		return dialog_failure(CDERR_STRUCTSIZE);
	const DWORD flags = request->Flags;
	if ((flags & PSD_ENABLEPAGESETUPHOOK && !request->lpfnPageSetupHook) || (flags & PSD_ENABLEPAGEPAINTHOOK && !request->lpfnPagePaintHook))
		return dialog_failure(CDERR_NOHOOK);
	if (flags & PSD_RETURNDEFAULT && (request->hDevMode || request->hDevNames))
		return dialog_failure(PDERR_RETDEFFAILURE);
	PageDialog dialog = {.request = request};
	set_dialog_error(0);
	dialog.hook = flags & PSD_ENABLEPAGESETUPHOOK ? (Hook)request->lpfnPageSetupHook : NULL;
	dialog.paint = flags & PSD_ENABLEPAGEPAINTHOOK ? (Hook)request->lpfnPagePaintHook : NULL;
	dialog.metric = flags & PSD_INHUNDREDTHSOFMILLIMETERS || (!(flags & PSD_INTHOUSANDTHSOFINCHES) && metric_locale());
	if (!device_open(&dialog.device, request->hDevMode, request->hDevNames, wide))
		return FALSE;
	const LONG usual = dialog.metric ? 2500 : 1000;
	measure_paper(&dialog);
	if (flags & PSD_MINMARGINS)
		dialog.least = request->rtMinMargin;
	else
		measure_least(&dialog);
	dialog.margin = flags & PSD_MARGINS ? request->rtMargin : (RECT){usual, usual, usual, usual};
	BOOL done = TRUE;
	for (int index = 0; index < 4; ++index)
		if (*edge_of(&dialog.margin, index) < *edge_of(&dialog.least, index)) {
			/* Margins of the program's own have to agree with each other. */
			if (flags & PSD_MARGINS && flags & PSD_MINMARGINS)
				done = dialog_failure(PDERR_INITFAILURE);
			*edge_of(&dialog.margin, index) = *edge_of(&dialog.least, index);
		}
	done = done && (flags & PSD_RETURNDEFAULT || ask(&dialog, wide)) && device_give(&dialog.device, &request->hDevMode, &request->hDevNames, wide, FALSE);
	if (done) {
		request->ptPaperSize = (POINT){dialog.paper.cx, dialog.paper.cy};
		request->rtMinMargin = dialog.least;
		request->rtMargin = dialog.margin;
		/* The unit is told to who left it to the user's. */
		request->Flags |= dialog.metric ? PSD_INHUNDREDTHSOFMILLIMETERS : PSD_INTHOUSANDTHSOFINCHES;
	}
	device_close(&dialog.device);
	return done;
}

BOOL WINAPI PageSetupDlgW(LPPAGESETUPDLGW request) { return page_setup(request, TRUE); }
BOOL WINAPI PageSetupDlgA(LPPAGESETUPDLGA request) { return page_setup((PAGESETUPDLGW *)request, FALSE); }
