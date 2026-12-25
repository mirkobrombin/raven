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
