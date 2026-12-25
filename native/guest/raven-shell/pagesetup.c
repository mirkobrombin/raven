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
