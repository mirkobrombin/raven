/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the printers the dialogs offer, and the two blocks of memory by which programs and dialogs tell each other of one:
 * a DEVMODE with its settings and a DEVNAMES with its names. */
#include "printing.h"
#include <stddef.h>

enum { PAPER_NAME = 64, TRAY_NAME = 24 };

const Spooler *spooler(void)
{
	static Spooler functions;
	static LONG loaded;
	if (!loaded) {
		const HMODULE library = LoadLibraryW(L"winspool.drv");
		if (!library)
			return NULL;
		functions.default_printer = (void *)GetProcAddress(library, "GetDefaultPrinterW");
		functions.list = (void *)GetProcAddress(library, "EnumPrintersW");
		functions.open = (void *)GetProcAddress(library, "OpenPrinterW");
		functions.close = (void *)GetProcAddress(library, "ClosePrinter");
		functions.about = (void *)GetProcAddress(library, "GetPrinterW");
		functions.properties = (void *)GetProcAddress(library, "DocumentPropertiesW");
		functions.capabilities = (void *)GetProcAddress(library, "DeviceCapabilitiesW");
		if (!functions.default_printer || !functions.list || !functions.open || !functions.close || !functions.about || !functions.properties ||
			!functions.capabilities)
			return NULL;
		InterlockedExchange(&loaded, 1);
	}
	return &functions;
}

/* ---- settings in both character sets ---- */

/* What lies between the two names is the same in both forms, and so is what comes after the second. */
enum {
	MIDDLE = offsetof(DEVMODEW, dmFormName) - offsetof(DEVMODEW, dmSpecVersion),
	LAST = sizeof(DEVMODEW) - offsetof(DEVMODEW, dmLogPixels),
};

static DEVMODEW *copy_mode(const DEVMODEW *from)
{
	DEVMODEW *made = ALLOC((SIZE_T)sizeof *made + from->dmDriverExtra);
	if (!made)
		return NULL;
	CopyMemory(made, from, min(from->dmSize, sizeof *made));
	CopyMemory(made + 1, (const BYTE *)from + from->dmSize, from->dmDriverExtra);
	made->dmSize = sizeof *made;
	return made;
}

static DEVMODEW *widen_mode(const DEVMODEA *from)
{
	DEVMODEW *made = ALLOC((SIZE_T)sizeof *made + from->dmDriverExtra);
	if (!made)
		return NULL;
	MultiByteToWideChar(CP_ACP, 0, (const char *)from->dmDeviceName, CCHDEVICENAME, made->dmDeviceName, CCHDEVICENAME);
	made->dmDeviceName[CCHDEVICENAME - 1] = 0;
	CopyMemory(&made->dmSpecVersion, &from->dmSpecVersion, MIDDLE);
	if (from->dmSize >= offsetof(DEVMODEA, dmLogPixels)) {
		MultiByteToWideChar(CP_ACP, 0, (const char *)from->dmFormName, CCHFORMNAME, made->dmFormName, CCHFORMNAME);
		made->dmFormName[CCHFORMNAME - 1] = 0;
		CopyMemory(&made->dmLogPixels, &from->dmLogPixels, min(from->dmSize - offsetof(DEVMODEA, dmLogPixels), LAST));
	}
	CopyMemory(made + 1, (const BYTE *)from + from->dmSize, from->dmDriverExtra);
	made->dmSize = sizeof *made;
	return made;
}

static void narrow_mode(DEVMODEA *made, const DEVMODEW *from)
{
	narrow_into((char *)made->dmDeviceName, CCHDEVICENAME, from->dmDeviceName);
	CopyMemory(&made->dmSpecVersion, &from->dmSpecVersion, MIDDLE);
	narrow_into((char *)made->dmFormName, CCHFORMNAME, from->dmFormName);
	CopyMemory(&made->dmLogPixels, &from->dmLogPixels, LAST);
	CopyMemory(made + 1, from + 1, from->dmDriverExtra);
	made->dmSize = sizeof *made;
}

static DEVMODEW *read_mode(HGLOBAL given, BOOL wide)
{
	const void *held = given ? GlobalLock(given) : NULL;
	DEVMODEW *made = NULL;
	if (held)
		made = wide ? copy_mode(held) : widen_mode(held);
	if (held)
		GlobalUnlock(given);
	return made;
}

/* ---- the printer itself ---- */

static BOOL read_names(HGLOBAL given, BOOL wide, WCHAR *printer)
{
	const DEVNAMES *names = given ? GlobalLock(given) : NULL;
	if (!names)
		return FALSE;
	if (wide)
		lstrcpynW(printer, (const WCHAR *)names + names->wDeviceOffset, MAX_PATH);
	else if (!MultiByteToWideChar(CP_ACP, 0, (const char *)names + names->wDeviceOffset, -1, printer, MAX_PATH))
		*printer = 0;
	GlobalUnlock(given);
	return *printer != 0;
}

/* All the printers there are, for the caller to free. */
static PRINTER_INFO_2W *all_printers(DWORD *count)
{
	const Spooler *by = spooler();
	DWORD size = 0;
	*count = 0;
	if (!by)
		return NULL;
	by->list(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, NULL, 2, NULL, 0, &size, count);
	PRINTER_INFO_2W *made = size ? ALLOC(size) : NULL;
	if (made && by->list(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, NULL, 2, (BYTE *)made, size, &size, count))
		return made;
	if (made)
		FREE(made);
	*count = 0;
	return NULL;
}

/* The settings alone keep only the first letters of a long name. */
static BOOL find_shortened(WCHAR *printer)
{
	DWORD count;
	PRINTER_INFO_2W *all = all_printers(&count);
	BOOL found = FALSE;
	for (DWORD index = 0; !found && index < count; ++index) {
		WCHAR start[CCHDEVICENAME];
		lstrcpynW(start, all[index].pPrinterName, CCHDEVICENAME);
		if ((found = !lstrcmpiW(start, printer)))
			lstrcpynW(printer, all[index].pPrinterName, MAX_PATH);
	}
	if (all)
		FREE(all);
	return found;
}

static void text_into(WCHAR *out, int capacity, const WCHAR *text) { lstrcpynW(out, text ? text : L"", capacity); }

BOOL device_choose(Device *device, const WCHAR *printer)
{
	const Spooler *by = spooler();
	HANDLE opened;
	WCHAR name[MAX_PATH];
	DWORD size = 0;
	lstrcpynW(name, printer, MAX_PATH);
	if (!by || !by->open(name, &opened, NULL))
		return FALSE;
	by->about(opened, 2, NULL, 0, &size);
	PRINTER_INFO_2W *about = size ? ALLOC(size) : NULL;
	const LONG room = by->properties(NULL, opened, name, NULL, NULL, 0);
	DEVMODEW *mode = room > 0 ? ALLOC(room) : NULL;
	const BOOL done = about && mode && by->about(opened, 2, (BYTE *)about, size, &size) &&
		by->properties(NULL, opened, name, mode, device->mode, DM_OUT_BUFFER | (device->mode ? DM_IN_BUFFER : 0)) >= 0;
	by->close(opened);
	if (done) {
		lstrcpyW(device->printer, name);
		text_into(device->driver, ARRAYSIZE(device->driver), about->pDriverName);
		text_into(device->port, ARRAYSIZE(device->port), about->pPortName);
		text_into(device->comment, ARRAYSIZE(device->comment), about->pComment);
		if (device->mode)
			FREE(device->mode);
		device->mode = mode;
	} else if (mode) {
		FREE(mode);
	}
	if (about)
		FREE(about);
	return done;
}

BOOL device_open(Device *device, HGLOBAL mode, HGLOBAL names, BOOL wide)
{
	const Spooler *by = spooler();
	WCHAR name[MAX_PATH] = L"";
	DWORD size = ARRAYSIZE(name);
	ZeroMemory(device, sizeof *device);
	if (!by)
		return dialog_failure(PDERR_LOADDRVFAILURE);
	device->mode = read_mode(mode, wide);
	if (!read_names(names, wide, name) && device->mode) {
		lstrcpynW(name, device->mode->dmDeviceName, CCHDEVICENAME);
		if (!find_shortened(name))
			*name = 0;
	}
	if (*name && device_choose(device, name))
		return TRUE;
	if (by->default_printer(name, &size) && device_choose(device, name))
		return TRUE;
	device_close(device);
	return dialog_failure(PDERR_NODEFAULTPRN);
}

void device_close(Device *device)
{
	if (device->mode)
		FREE(device->mode);
	device->mode = NULL;
}

static void *again(HGLOBAL *handle, SIZE_T size)
{
	HGLOBAL made = *handle ? GlobalReAlloc(*handle, size, GMEM_MOVEABLE | GMEM_ZEROINIT) : NULL;
	if (!made && (made = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size)) && *handle)
		GlobalFree(*handle);
	if (!made)
		return NULL;
	*handle = made;
	return GlobalLock(made);
}

BOOL device_give(const Device *device, HGLOBAL *mode, HGLOBAL *names, BOOL wide, BOOL to_file)
{
	const Spooler *by = spooler();
	const WCHAR *const texts[] = {L"winspool", device->printer, to_file ? L"FILE:" : device->port};
	WCHAR standard[MAX_PATH] = L"";
	DWORD room = ARRAYSIZE(standard);
	SIZE_T total = 0;
	int lengths[3];
	for (int index = 0; index < 3; ++index)
		total += lengths[index] = wide ? lstrlenW(texts[index]) + 1 : WideCharToMultiByte(CP_ACP, 0, texts[index], -1, NULL, 0, NULL, NULL);
	const SIZE_T unit = wide ? sizeof(WCHAR) : 1;
	void *settings = again(mode, (wide ? sizeof(DEVMODEW) : sizeof(DEVMODEA)) + device->mode->dmDriverExtra);
	DEVNAMES *said = again(names, sizeof *said + total * unit);
	if (settings && wide)
		CopyMemory(settings, device->mode, (SIZE_T)device->mode->dmSize + device->mode->dmDriverExtra);
	else if (settings)
		narrow_mode(settings, device->mode);
	if (said) {
		WORD at = (WORD)(sizeof *said / unit);
		WORD *const offsets[] = {&said->wDriverOffset, &said->wDeviceOffset, &said->wOutputOffset};
		for (int index = 0; index < 3; at += (WORD)lengths[index++]) {
			*offsets[index] = at;
			if (wide)
				CopyMemory((WCHAR *)said + at, texts[index], (SIZE_T)lengths[index] * sizeof(WCHAR));
			else
				WideCharToMultiByte(CP_ACP, 0, texts[index], -1, (char *)said + at, lengths[index], NULL, NULL);
		}
		said->wDefault = by->default_printer(standard, &room) && !lstrcmpiW(standard, device->printer) ? DN_DEFAULTPRN : 0;
		GlobalUnlock(*names);
	}
	if (settings)
		GlobalUnlock(*mode);
	return settings && said ? TRUE : dialog_failure(CDERR_MEMALLOCFAILURE);
}

HDC device_context(const Device *device, BOOL information)
{
	return information ? CreateICW(L"WINSPOOL", device->printer, NULL, device->mode) : CreateDCW(L"WINSPOOL", device->printer, NULL, device->mode);
}

int device_asks(const Device *device, WORD capability, void *out)
{
	const int count = spooler()->capabilities(device->printer, device->port, capability, out, device->mode);
	return count < 0 ? 0 : count;
}

/* ---- the lists of a printer's papers and trays ---- */

static void *entries(const Device *device, WORD capability, SIZE_T size, int *count)
{
	*count = device_asks(device, capability, NULL);
	void *made = *count ? ALLOC(*count * size) : NULL;
	if (made)
		*count = device_asks(device, capability, made);
	else
		*count = 0;
	return made;
}

SIZE device_paper(const Device *device)
{
	const DEVMODEW *mode = device->mode;
	SIZE paper = {2100, 2970};
	int count, places;
	WORD *numbers = entries(device, DC_PAPERS, sizeof *numbers, &count);
	POINT *sizes = entries(device, DC_PAPERSIZE, sizeof *sizes, &places);
	for (int index = 0; numbers && sizes && index < count && index < places; ++index)
		if (numbers[index] == mode->dmPaperSize)
			paper = (SIZE){sizes[index].x, sizes[index].y};
	if (numbers)
		FREE(numbers);
	if (sizes)
		FREE(sizes);
	if (mode->dmFields & DM_PAPERWIDTH && mode->dmPaperWidth > 0)
		paper.cx = mode->dmPaperWidth;
	if (mode->dmFields & DM_PAPERLENGTH && mode->dmPaperLength > 0)
		paper.cy = mode->dmPaperLength;
	return mode->dmFields & DM_ORIENTATION && mode->dmOrientation == DMORIENT_LANDSCAPE ? (SIZE){paper.cy, paper.cx} : paper;
}

static void fill_list(HWND list, const Device *device, WORD names, int length, WORD numbers, int chosen)
{
	int count, places;
	WCHAR *texts = entries(device, names, (SIZE_T)length * sizeof *texts, &count);
	WORD *values = entries(device, numbers, sizeof *values, &places);
	SendMessageW(list, CB_RESETCONTENT, 0, 0);
	for (int index = 0; texts && values && index < count && index < places; ++index) {
		WCHAR name[PAPER_NAME + 1];
		/* A name that fills its place has no end of its own. */
		lstrcpynW(name, texts + index * length, length + 1);
		const LRESULT place = SendMessageW(list, CB_ADDSTRING, 0, (LPARAM)name);
		SendMessageW(list, CB_SETITEMDATA, (WPARAM)place, values[index]);
	}
	for (int index = (int)SendMessageW(list, CB_GETCOUNT, 0, 0) - 1; index >= 0; --index)
		if (!index || SendMessageW(list, CB_GETITEMDATA, (WPARAM)index, 0) == chosen) {
			SendMessageW(list, CB_SETCURSEL, (WPARAM)index, 0);
			break;
		}
	if (texts)
		FREE(texts);
	if (values)
		FREE(values);
}

static int taken(HWND list)
{
	const LRESULT place = SendMessageW(list, CB_GETCURSEL, 0, 0);
	return place < 0 ? -1 : (int)SendMessageW(list, CB_GETITEMDATA, (WPARAM)place, 0);
}

void fill_papers(HWND list, const Device *device) { fill_list(list, device, DC_PAPERNAMES, PAPER_NAME, DC_PAPERS, device->mode->dmPaperSize); }
void fill_trays(HWND list, const Device *device) { fill_list(list, device, DC_BINNAMES, TRAY_NAME, DC_BINS, device->mode->dmDefaultSource); }

void take_paper(HWND list, Device *device)
{
	const int number = taken(list);
	if (number < 0 || (device->mode->dmPaperSize == number && device->mode->dmFields & DM_PAPERSIZE))
		return;
	device->mode->dmPaperSize = (short)number;
	/* A size told in numbers was that of the paper before. */
	device->mode->dmFields = (device->mode->dmFields | DM_PAPERSIZE) & ~(DWORD)(DM_PAPERWIDTH | DM_PAPERLENGTH);
}

void take_tray(HWND list, Device *device)
{
	const int number = taken(list);
	if (number < 0)
		return;
	device->mode->dmDefaultSource = (short)number;
	device->mode->dmFields |= DM_DEFAULTSOURCE;
}

void set_landscape(Device *device, BOOL landscape)
{
	device->mode->dmOrientation = landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
	device->mode->dmFields |= DM_ORIENTATION;
}

void fill_printers(HWND list, const Device *device)
{
	DWORD count;
	PRINTER_INFO_2W *all = all_printers(&count);
	SendMessageW(list, CB_RESETCONTENT, 0, 0);
	for (DWORD index = 0; index < count; ++index)
		SendMessageW(list, CB_ADDSTRING, 0, (LPARAM)all[index].pPrinterName);
	SendMessageW(list, CB_SELECTSTRING, (WPARAM)-1, (LPARAM)device->printer);
	const LRESULT exact = SendMessageW(list, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)device->printer);
	if (exact >= 0)
		SendMessageW(list, CB_SETCURSEL, (WPARAM)exact, 0);
	if (all)
		FREE(all);
}

BOOL take_printer(HWND list, Device *device)
{
	WCHAR name[MAX_PATH];
	const LRESULT place = SendMessageW(list, CB_GETCURSEL, 0, 0);
	if (place < 0 || SendMessageW(list, CB_GETLBTEXTLEN, (WPARAM)place, 0) >= MAX_PATH)
		return FALSE;
	SendMessageW(list, CB_GETLBTEXT, (WPARAM)place, (LPARAM)name);
	return !lstrcmpW(name, device->printer) || device_choose(device, name);
}
