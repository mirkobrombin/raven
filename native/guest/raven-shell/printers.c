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
