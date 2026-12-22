/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * A document of two pages for the printer "Office" of its prefix: the first upright with a black square, the second turned with a red one.
 * The exit code names the first check that failed; the script that runs it reads the file the printer was given. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winspool.h>

static WCHAR name[] = L"Office";
static union {
	DEVMODEW mode;
	BYTE bytes[4096];
} settings, found;
static int asked;

static BOOL CALLBACK go_on(HDC context, int error)
{
	++asked;
	return context && !error;
}

static int spooler(void)
{
	HANDLE printer;
	DWORD needed = 0, count = 0;
	WORD papers[64];
	POINT sizes[64];
	if (!OpenPrinterW(name, &printer, NULL))
		return 10;
	if (DocumentPropertiesW(NULL, printer, name, NULL, NULL, 0) != sizeof(DEVMODEW) || DocumentPropertiesW(NULL, printer, name, &settings.mode, NULL, DM_OUT_BUFFER) != IDOK)
		return 11;
	if (settings.mode.dmPaperSize != DMPAPER_A4 || settings.mode.dmPrintQuality != 300 || lstrcmpW(settings.mode.dmDeviceName, name))
		return 12;
	if (GetPrinterW(printer, 2, NULL, 0, &needed) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed > sizeof found || !GetPrinterW(printer, 2, found.bytes, sizeof found, &needed))
		return 13;
	const PRINTER_INFO_2W *info = (const PRINTER_INFO_2W *)found.bytes;
	if (lstrcmpW(info->pPrinterName, name) || !info->pDevMode || info->pDevMode->dmSize != sizeof(DEVMODEW) || lstrcmpW(info->pPrintProcessor, L"winprint") || info->cJobs)
		return 14;
	if (!GetPrinterDriverW(printer, NULL, 2, found.bytes, sizeof found, &needed) || ((const DRIVER_INFO_2W *)found.bytes)->cVersion != 3)
		return 15;
	const DWORD kinds = DeviceCapabilitiesW(name, NULL, DC_PAPERS, NULL, NULL);
	if (kinds < 5 || kinds > 64 || DeviceCapabilitiesW(name, NULL, DC_PAPERS, (LPWSTR)papers, NULL) != kinds || DeviceCapabilitiesW(name, NULL, DC_PAPERSIZE, (LPWSTR)sizes, NULL) != kinds)
		return 16;
	for (DWORD at = 0; at < kinds; ++at)
		if (papers[at] == DMPAPER_A4 && (sizes[at].x != 2100 || sizes[at].y != 2970))
			return 17;
	if (DeviceCapabilitiesW(L"No such printer", NULL, DC_COPIES, NULL, NULL) != (DWORD)-1)
		return 18;
	if (!EnumFormsW(printer, 1, found.bytes, sizeof found, &needed, &count) || count != kinds || ((const FORM_INFO_1W *)found.bytes)[0].Size.cx != 215900)
		return 19;
	if (!EnumJobsW(printer, 0, 10, 1, NULL, 0, &needed, &count) || count)
		return 20;
	return ClosePrinter(printer) ? 0 : 21;
}

int raven_entry(void)
{
	static DOCINFOW document = {sizeof document, L"Two pages"};
	const int code = QUERYESCSUPPORT;
	int failed = spooler();
	if (failed)
		return failed;
	const HDC printer = CreateDCW(L"WINSPOOL", name, NULL, NULL);
	if (!printer || CreateDCW(L"WINSPOOL", L"No such printer", NULL, NULL))
		return 30;
	if (GetDeviceCaps(printer, TECHNOLOGY) != DT_RASPRINTER || GetDeviceCaps(printer, LOGPIXELSX) != 300 || GetDeviceCaps(printer, PHYSICALWIDTH) != 2480 ||
		GetDeviceCaps(printer, VERTRES) != 3507 || GetDeviceCaps(printer, HORZSIZE) != 210)
		return 31;
	const HDC memory = CreateCompatibleDC(printer);
	if (GetDeviceCaps(memory, LOGPIXELSY) != 300 || StartDocW(memory, &document) > 0)
		return 32;
	DeleteDC(memory);
	if (StartPage(printer) > 0 || ExtEscape(printer, QUERYESCSUPPORT, sizeof code, (LPCSTR)&code, 0, NULL) != 1 || SetAbortProc(printer, go_on) <= 0)
		return 33;
	if (StartDocW(printer, &document) <= 0 || StartPage(printer) <= 0)
		return 34;
	if (!PatBlt(printer, 300, 600, 150, 150, BLACKNESS) || EndPage(printer) <= 0 || asked != 1)
		return 35;
	/* The second page is turned, and measured in tenths of a millimetre from its top left corner downwards. */
	settings.mode.dmFields = DM_ORIENTATION;
	settings.mode.dmOrientation = DMORIENT_LANDSCAPE;
	if (ResetDCW(printer, &settings.mode) != printer || GetDeviceCaps(printer, HORZRES) != 3507 || StartPage(printer) <= 0)
		return 36;
	const RECT square = {254, -508, 508, -762};
	const HBRUSH red = CreateSolidBrush(RGB(255, 0, 0));
	if (!SetMapMode(printer, MM_LOMETRIC) || !FillRect(printer, &square, red) || EndPage(printer) <= 0 || asked != 2)
		return 37;
	if (EndDoc(printer) <= 0 || EndPage(printer) > 0)
		return 38;
	/* A document given up leaves nothing. */
	if (StartDocW(printer, &document) <= 0 || StartPage(printer) <= 0 || AbortDoc(printer) <= 0)
		return 39;
	return DeleteDC(printer) ? 0 : 40;
}
